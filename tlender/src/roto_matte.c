// The key's fine matte (roto_matte.h): the adaptive trimap, ViTMatte in tiles through nn_runtime.h, the own matting
// and the quality measures.
#include "roto_matte.h"

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mocap_models.h"
#include "nn_runtime.h"
#include "platform.h"
#include "roto_cutout.h"

void roto_matte_params_default(RotoMatteParams* p) {
    memset(p, 0, sizeof *p);
    p->matting = ROTO_MATTING_AUTO;
    p->band = 0.004f;
    p->detail = 20.0f;
    p->tile = 1024;
    p->high_quality = true;
    p->screen = 0;
    p->screen_rgb[0] = -1.0f;
    p->screen_weight = 0.7f;
}

static RotoMatteReport s_report;
const RotoMatteReport* roto_matte_last_report(void) { return &s_report; }

static uint8_t* s_last_tri;
static int s_last_w, s_last_h;
const uint8_t* roto_matte_last_trimap(int* w, int* h) {
    *w = s_last_w, *h = s_last_h;
    return s_last_tri;
}
static void keep_trimap(const uint8_t* tri, int w, int h) {
    if (s_last_w * s_last_h != w * h) {
        free(s_last_tri);
        s_last_tri = malloc((size_t)w * h);
    }
    s_last_w = s_last_tri ? w : 0, s_last_h = s_last_tri ? h : 0;
    if (s_last_tri) memcpy(s_last_tri, tri, (size_t)w * h);
}

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }

// --- Distances ----------------------------------------------------------------------------------------------------------

// Felzenszwalb & Huttenlocher's exact squared distance in 1D (lower envelope of parabolas): f in, d out (n each), v
// (n) and z (n + 1) scratch.
static void edt_1d(const float* f, int n, float* d, int* v, double* z) {
    int k = 0;
    v[0] = 0, z[0] = -1e30, z[1] = 1e30;
    for (int q = 1; q < n; q++) {
        double s;
        for (;;) {
            int p = v[k];
            s = (((double)f[q] + (double)q * q) - ((double)f[p] + (double)p * p)) / (2.0 * (double)(q - p));
            if (s <= z[k] && k > 0) k--;
            else break;
        }
        k++;
        v[k] = q, z[k] = s, z[k + 1] = 1e30;
    }
    k = 0;
    for (int q = 0; q < n; q++) {
        while (z[k + 1] < (double)q) k++;
        float dq = (float)(q - v[k]);
        d[q] = dq * dq + f[v[k]];
    }
}

typedef struct EdtJob {
    float* g; // w * h: in the squared distance of the sites (0) and the rest (big), out the result
    int w, h;
} EdtJob;

// One line (stride apart) of g through edt_1d.
static void edt_line(float* g, int n, size_t stride) {
    float* f = malloc(sizeof(float) * (size_t)n * 2);
    int* v = malloc(sizeof(int) * (size_t)n);
    double* z = malloc(sizeof(double) * (size_t)(n + 1));
    if (f && v && z) {
        for (int i = 0; i < n; i++) f[i] = g[(size_t)i * stride];
        edt_1d(f, n, f + n, v, z);
        for (int i = 0; i < n; i++) g[(size_t)i * stride] = f[n + i];
    }
    free(f), free(v), free(z);
}

static void edt_cols(void* arg, int x) {
    EdtJob* j = arg;
    edt_line(j->g + x, j->h, (size_t)j->w);
}

static void edt_rows(void* arg, int y) {
    EdtJob* j = arg;
    edt_line(j->g + (size_t)y * j->w, j->w, 1);
}

// The Euclidean distance (pixels) of every pixel to the nearest pixel with site != 0 (w * h, in place into out).
static void edt(const uint8_t* site, int w, int h, float* out) {
    const float big = 1e12f;
    for (size_t i = 0; i < (size_t)w * h; i++) out[i] = site[i] ? 0.0f : big;
    EdtJob j = { out, w, h };
    if ((long)w * h > 200000) {
        tl_parallel_for(w, edt_cols, &j);
        tl_parallel_for(h, edt_rows, &j);
    } else {
        for (int x = 0; x < w; x++) edt_cols(&j, x);
        for (int y = 0; y < h; y++) edt_rows(&j, y);
    }
    for (size_t i = 0; i < (size_t)w * h; i++) out[i] = sqrtf(out[i]);
}

// Signed distance to the edge of a binary label (> 0 inside), pixels: half a pixel at the edge on each side.
static bool signed_dist(const uint8_t* bin, int w, int h, float* sd) {
    size_t n = (size_t)w * h;
    float* din = malloc(sizeof(float) * n);
    uint8_t* inv = malloc(n);
    if (!din || !inv) {
        free(din), free(inv);
        return false;
    }
    for (size_t i = 0; i < n; i++) inv[i] = !bin[i];
    edt(inv, w, h, din); // inside: the distance to the outside
    edt(bin, w, h, sd);  // outside: the distance to the inside
    for (size_t i = 0; i < n; i++) sd[i] = bin[i] ? din[i] - 0.5f : -(sd[i] - 0.5f);
    free(din), free(inv);
    return true;
}

// --- Push-pull: a smooth fill of colors known at some pixels (Gortler et al. 1996) ---------------------------------------

// rgb (3 per pixel) known where wgt > 0 (0..1): after the call every pixel has a color, the weighted mean of the known
// ones around it at the scale where they are found. False without memory.
static bool push_pull(float* rgb, float* wgt, int w, int h) {
    if (w <= 1 && h <= 1) return true;
    int cw = (w + 1) / 2, chh = (h + 1) / 2;
    float* crgb = calloc((size_t)cw * chh * 3, sizeof(float));
    float* cw8 = calloc((size_t)cw * chh, sizeof(float));
    if (!crgb || !cw8) {
        free(crgb), free(cw8);
        return false;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x, c = (size_t)(y / 2) * cw + x / 2;
            float wv = wgt[i];
            if (wv <= 0) continue;
            cw8[c] += wv;
            crgb[c * 3] += rgb[i * 3] * wv, crgb[c * 3 + 1] += rgb[i * 3 + 1] * wv, crgb[c * 3 + 2] += rgb[i * 3 + 2] * wv;
        }
    for (size_t c = 0; c < (size_t)cw * chh; c++)
        if (cw8[c] > 0) {
            crgb[c * 3] /= cw8[c], crgb[c * 3 + 1] /= cw8[c], crgb[c * 3 + 2] /= cw8[c];
            if (cw8[c] > 1) cw8[c] = 1;
        }
    bool ok = push_pull(crgb, cw8, cw, chh);
    if (ok)
        for (int y = 0; y < h; y++) {
            float sy = ((float)y + 0.5f) * 0.5f - 0.5f;
            int y0 = (int)floorf(sy);
            float fy = sy - (float)y0;
            int ya = imin(imax(y0, 0), chh - 1), yb = imin(imax(y0 + 1, 0), chh - 1);
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                if (wgt[i] >= 1) continue;
                float sx = ((float)x + 0.5f) * 0.5f - 0.5f;
                int x0 = (int)floorf(sx);
                float fx = sx - (float)x0;
                int xa = imin(imax(x0, 0), cw - 1), xb = imin(imax(x0 + 1, 0), cw - 1);
                for (int k = 0; k < 3; k++) {
                    float v = (crgb[((size_t)ya * cw + xa) * 3 + k] * (1 - fx) + crgb[((size_t)ya * cw + xb) * 3 + k] * fx) * (1 - fy) +
                              (crgb[((size_t)yb * cw + xa) * 3 + k] * (1 - fx) + crgb[((size_t)yb * cw + xb) * 3 + k] * fx) * fy;
                    rgb[i * 3 + k] = rgb[i * 3 + k] * wgt[i] + v * (1 - wgt[i]);
                }
                wgt[i] = 1;
            }
        }
    free(crgb), free(cw8);
    return ok;
}

// The colors of the object and of the background carried over a crop (x0, y0, cw x ch of img): F from the pixels with
// lab == 1, B from lab == 0 (255: not a sample). F / B: 3 * cw * ch. False when a side has no sample (or no memory).
static bool fg_bg_colors(const RotoRGB* img, int x0, int y0, int cw, int ch, const uint8_t* lab, float* F, float* B) {
    size_t n = (size_t)cw * ch;
    float* wf = malloc(sizeof(float) * n);
    float* wb = malloc(sizeof(float) * n);
    if (!wf || !wb) {
        free(wf), free(wb);
        return false;
    }
    long nf = 0, nb = 0;
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) {
            size_t i = (size_t)y * cw + x;
            const float* c = img->p + ((size_t)(y + y0) * img->w + x + x0) * 3;
            memcpy(F + i * 3, c, sizeof(float) * 3);
            memcpy(B + i * 3, c, sizeof(float) * 3);
            wf[i] = lab[i] == 1 ? 1.0f : 0.0f, wb[i] = lab[i] == 0 ? 1.0f : 0.0f;
            nf += lab[i] == 1, nb += lab[i] == 0;
        }
    bool ok = nf > 0 && nb > 0 && push_pull(F, wf, cw, ch) && push_pull(B, wb, cw, ch);
    free(wf), free(wb);
    return ok;
}

// The alpha that explains color I between F and B (the projection on the line), and how far I is from the line and
// how far F and B are apart.
static float project_alpha(const float* I, const float* F, const float* B, float* resid, float* sep) {
    float d0 = F[0] - B[0], d1 = F[1] - B[1], d2 = F[2] - B[2];
    float e0 = I[0] - B[0], e1 = I[1] - B[1], e2 = I[2] - B[2];
    float dd = d0 * d0 + d1 * d1 + d2 * d2;
    float a = (e0 * d0 + e1 * d1 + e2 * d2) / (dd + 1e-5f);
    float ac = clamp01(a);
    float r0 = e0 - ac * d0, r1 = e1 - ac * d1, r2 = e2 - ac * d2;
    if (resid) *resid = sqrtf(r0 * r0 + r1 * r1 + r2 * r2);
    if (sep) *sep = sqrtf(dd);
    return a;
}

// --- The adaptive trimap ----------------------------------------------------------------------------------------------------

static void stamp_pins(const RotoSeedPx* pins, int w, int h, uint8_t* trimap) {
    for (int k = 0; pins && k < pins->count; k++) {
        float r = pins->radii && pins->radii[k] > 0 ? pins->radii[k] : pins->radius;
        if (r < 1.0f) r = 1.0f;
        float cx = pins->pts[k][0], cy = pins->pts[k][1];
        uint8_t v = pins->pts[k][2] > 0.5f ? ROTO_TRI_FG : ROTO_TRI_BG;
        for (int y = imax((int)floorf(cy - r), 0); y <= imin((int)ceilf(cy + r), h - 1); y++)
            for (int x = imax((int)floorf(cx - r), 0); x <= imin((int)ceilf(cx + r), w - 1); x++) {
                float dx = (float)x + 0.5f - cx, dy = (float)y + 0.5f - cy;
                if (dx * dx + dy * dy <= r * r) trimap[(size_t)y * w + x] = v;
            }
    }
}

// The segmentation's holes that are the object (bin, cw x ch at x0, y0 of the frame, 0/1, filled in place): a region of
// background (8 neighbors) that does not reach the crop's border is a hole; it is filled when SAM 2 was only unsure there
// (its probability a mean of 0.2 or more and at most a tenth of it under 0.05: a dark waistband or hem over a dark
// wardrobe at 0.3..0.4), never where it saw background (the gap between an arm and the body: a median of 0.01, three
// quarters under 0.05). Without the probability only specks (up to (2 base)^2 px) are filled. A gap that reaches the
// outside (between the legs down to the floor) is not a hole. seen (cn) and queue (cn) are scratch; the filled pixels
// become object in trimap (w wide). The tester's failure of 25/11/2026: the holes stayed background with an unknown
// ring and ViTMatte left the shorts at 227..251.
// Grows the background region already in queue[0..qt) (marked in seen) through its 8 neighbors; returns its size.
static int grow_background(const uint8_t* bin, int cw, int ch, uint8_t* seen, int* queue, int qt) {
    for (int qh = 0; qh < qt; qh++) {
        int i = queue[qh], x = i % cw, y = i / cw;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= cw || ny >= ch) continue;
                int j = ny * cw + nx;
                if (!bin[j] && !seen[j]) seen[j] = 1, queue[qt++] = j;
            }
    }
    return qt;
}

static void fill_holes(uint8_t* bin, int cw, int ch, int x0, int y0, int w, const float* prob, float base, uint8_t* seen,
                       int* queue, uint8_t* trimap) {
    size_t cn = (size_t)cw * ch;
    memset(seen, 0, cn);
    int qt = 0; // the outside: the background that touches the crop's border
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++) {
            size_t i = (size_t)y * cw + x;
            if ((x == 0 || y == 0 || x == cw - 1 || y == ch - 1) && !bin[i]) seen[i] = 1, queue[qt++] = (int)i;
        }
    grow_background(bin, cw, ch, seen, queue, qt);
    for (size_t s = 0; s < cn; s++) { // what is left: each hole in turn
        if (bin[s] || seen[s]) continue;
        seen[s] = 1, queue[0] = (int)s;
        int n = grow_background(bin, cw, ch, seen, queue, 1);
        bool fill;
        if (prob) {
            double sum = 0;
            long low = 0;
            for (int k = 0; k < n; k++) {
                float pv = prob[(size_t)(queue[k] / cw + y0) * w + queue[k] % cw + x0];
                sum += pv, low += pv < 0.05f;
            }
            fill = sum >= 0.2 * n && low * 10 <= n;
        } else {
            fill = (float)n <= 4.0f * base * base;
        }
        for (int k = 0; fill && k < n; k++) {
            bin[queue[k]] = 1;
            trimap[(size_t)(queue[k] / cw + y0) * w + queue[k] % cw + x0] = ROTO_TRI_FG;
        }
    }
}

// SAM 2's lean toward the object next to its mask (bin, cw x ch at x0, y0 of the frame, grown in place): the pixels
// it left out with a probability of ROTO_LEAN or more, connected to the mask through such pixels, unless the colors
// say background. Over a dark object in front of a dark background SAM 2 stays unsure (0.07..0.47 on the shorts'
// sides over the wardrobe, ~0 on the wall next to them) and its cut at 0.5 left a strip of the object out; the
// trimap's band around that wrong edge reached 45 px into the shorts and ViTMatte gave them 0.6..0.98 (the tester's
// failure of 25/11/2026, frame 1 of the reference video). Where the edge is blind (ec, edge_contrast, under `blind`)
// SAM's lean decides; elsewhere the color of the mask's pixel it grew from against the background's (B, carried over
// the crop): a smear of SAM's low resolution beside a leg is the wall's color. That color is carried unchanged, never
// blended along the way (it would drift down a soft edge's ramp), and taken from the image, not from the object's
// colors carried over the crop (fg_bg_colors mixed the arm into the shorts' side). The grown pixels become object in
// trimap.
#define ROTO_LEAN 0.15f
// An edge whose sides differ by less than this (edge_contrast, RGB 0..1) is blind: the image does not show it (the
// shorts 0.08 0.09 0.10 over the wardrobe's shadow 0.07 0.08 0.08). Matting cannot place it from the colors there, so
// the trimap keeps the segmentation's inside sure and puts the band only outside it.
#define ROTO_BLIND 0.06f
enum { SAYS_NOTHING, SAYS_BLIND }; // what the image says at a pixel of the band (roto_trimap)
static bool grow_lean(const RotoRGB* img, uint8_t* bin, int cw, int ch, int x0, int y0, int w, const float* prob,
                      const float* B, const float* ec, float blind, int* queue, uint8_t* trimap) {
    float* Fo = malloc(sizeof(float) * (size_t)cw * ch * 3); // the color of the mask's pixel it grew from
    if (!Fo) return false;
    int qt = 0;
    for (int y = 0; y < ch; y++)
        for (int x = 0; x < cw; x++)
            if (bin[(size_t)y * cw + x]) {
                int i = y * cw + x;
                memcpy(Fo + (size_t)i * 3, img->p + ((size_t)(y + y0) * w + x + x0) * 3, sizeof(float) * 3);
                queue[qt++] = i;
            }
    int first = qt;
    for (int qh = 0; qh < qt; qh++) {
        int i = queue[qh], x = i % cw, y = i / cw;
        for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++) {
                int nx = x + dx, ny = y + dy;
                if (nx < 0 || ny < 0 || nx >= cw || ny >= ch) continue;
                int j = ny * cw + nx;
                if (bin[j]) continue;
                size_t gi = (size_t)(ny + y0) * w + nx + x0;
                if (prob[gi] < ROTO_LEAN) continue;
                const float* I = img->p + gi * 3;
                if (!(ec[j] >= 0 && ec[j] < blind)) { // an edge the image shows: the colors decide
                    float resid, sep;
                    float a = project_alpha(I, Fo + (size_t)i * 3, B + (size_t)j * 3, &resid, &sep);
                    if (sep > 0.08f && resid < 0.5f * sep && a < 0.5f) continue; // the background's color
                }
                bin[j] = 1, queue[qt++] = j;
                memcpy(Fo + (size_t)j * 3, Fo + (size_t)i * 3, sizeof(float) * 3); // carried unchanged (no drift)
                trimap[gi] = ROTO_TRI_FG;
            }
    }
    free(Fo);
    return qt > first;
}

// Box sums of radius r over a (w x h, in place); tmp: w * h scratch.
static void box_sum(float* a, int w, int h, int r, float* tmp) {
    for (int y = 0; y < h; y++) {
        const float* row = a + (size_t)y * w;
        float* o = tmp + (size_t)y * w;
        double s = 0;
        for (int x = 0; x <= imin(r, w - 1); x++) s += row[x];
        for (int x = 0; x < w; x++) {
            o[x] = (float)s;
            if (x + r + 1 < w) s += row[x + r + 1];
            if (x - r >= 0) s -= row[x - r];
        }
    }
    for (int x = 0; x < w; x++) {
        double s = 0;
        for (int y = 0; y <= imin(r, h - 1); y++) s += tmp[(size_t)y * w + x];
        for (int y = 0; y < h; y++) {
            a[(size_t)y * w + x] = (float)s;
            if (y + r + 1 < h) s += tmp[(size_t)(y + r + 1) * w + x];
            if (y - r >= 0) s -= tmp[(size_t)(y - r) * w + x];
        }
    }
}

// How visible the edge is around each pixel of the crop (cw x ch at x0, y0; sd: the signed distance to the mask's
// edge): the distance between the mean colors of a thin shell just inside the edge (sd 1..1 + base) and one just
// outside it (-1 - base..-1) within base + 2 px; -1 where a shell has no pixels there. Local on purpose: the colors
// carried over the crop (fg_bg_colors) mix what lies around, and over the shorts' side they took the hand just above for
// the object's color. out: cn; false without memory.
static bool edge_contrast(const RotoRGB* img, int x0, int y0, int cw, int ch, const float* sd, float base, float* out) {
    size_t cn = (size_t)cw * ch;
    float* buf = malloc(sizeof(float) * cn * 5);
    if (!buf) return false;
    float *ni = buf, *no = buf + cn, *vi = buf + 2 * cn, *vo = buf + 3 * cn, *tmp = buf + 4 * cn;
    int r = (int)ceilf(base) + 2;
    for (size_t i = 0; i < cn; i++) {
        ni[i] = sd[i] >= 1.0f && sd[i] <= 1.0f + base ? 1.0f : 0.0f;
        no[i] = sd[i] <= -1.0f && sd[i] >= -1.0f - base ? 1.0f : 0.0f;
        out[i] = 0;
    }
    box_sum(ni, cw, ch, r, tmp);
    box_sum(no, cw, ch, r, tmp);
    for (int c = 0; c < 3; c++) {
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                size_t i = (size_t)y * cw + x;
                float v = img->p[((size_t)(y + y0) * img->w + x + x0) * 3 + c];
                vi[i] = sd[i] >= 1.0f && sd[i] <= 1.0f + base ? v : 0.0f;
                vo[i] = sd[i] <= -1.0f && sd[i] >= -1.0f - base ? v : 0.0f;
            }
        box_sum(vi, cw, ch, r, tmp);
        box_sum(vo, cw, ch, r, tmp);
        for (size_t i = 0; i < cn; i++)
            if (ni[i] >= 3 && no[i] >= 3) {
                float d = vi[i] / ni[i] - vo[i] / no[i];
                out[i] += d * d;
            }
    }
    for (size_t i = 0; i < cn; i++) out[i] = ni[i] >= 3 && no[i] >= 3 ? sqrtf(out[i]) : -1.0f;
    free(buf);
    return true;
}

bool roto_trimap(const RotoRGB* img, const uint8_t* coarse, const float* prob, const RotoSeedPx* pins,
                 const RotoMatteParams* pp, uint8_t* trimap) {
    RotoMatteParams def;
    if (!pp) roto_matte_params_default(&def), pp = &def;
    int w = img->w, h = img->h;
    size_t n = (size_t)w * h;
    int L = imax(w, h);
    float base = fmaxf(2.0f, pp->band * (float)L);
    float maxw = fmaxf(base + 2.0f, base * (pp->detail > 1 ? pp->detail : 1));
    // hair reaches out with the object's size, not the frame's: a third of the side of a square of the object's area
    // (a head and shoulders at 640 x 480: ~90 px), up to a fifth of the frame
    long fg = 0;
    for (size_t i = 0; i < n; i++) fg += coarse[i] >= 128;
    maxw = fmaxf(maxw, fminf(0.3f * sqrtf((float)fg) * (pp->detail > 1 ? pp->detail : 1) / 20.0f, 0.2f * (float)L));
    if (maxw < base + 2.0f) maxw = base + 2.0f;
    // the edge's box
    int bx0 = w, by0 = h, bx1 = -1, by1 = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            bool v = coarse[i] >= 128;
            trimap[i] = v ? ROTO_TRI_FG : ROTO_TRI_BG;
            bool edge = (x + 1 < w && (coarse[i + 1] >= 128) != v) || (y + 1 < h && (coarse[i + w] >= 128) != v) ||
                        (prob && prob[i] > 0.1f && prob[i] < 0.9f) || (coarse[i] > 8 && coarse[i] < 247);
            if (edge) {
                if (x < bx0) bx0 = x;
                if (x > bx1) bx1 = x;
                if (y < by0) by0 = y;
                if (y > by1) by1 = y;
            }
        }
    if (bx1 < 0) {
        stamp_pins(pins, w, h, trimap);
        return true;
    }
    int m = (int)ceilf(maxw) + 4;
    int x0 = imax(bx0 - m, 0), y0 = imax(by0 - m, 0), x1 = imin(bx1 + m + 1, w), y1 = imin(by1 + m + 1, h);
    int cw = x1 - x0, ch = y1 - y0;
    size_t cn = (size_t)cw * ch;
    uint8_t* bin = malloc(cn);
    uint8_t* lab = malloc(cn);
    uint8_t* unk = calloc(cn, 1);
    uint8_t* flag = malloc(cn);
    float* sd = malloc(sizeof(float) * cn);
    float* S = malloc(sizeof(float) * cn);
    float* F = malloc(sizeof(float) * cn * 3);
    float* B = malloc(sizeof(float) * cn * 3);
    int* queue = malloc(sizeof(int) * cn);
    float* ec = malloc(sizeof(float) * cn);
    bool ok = bin && lab && unk && flag && sd && S && F && B && queue && ec;
    if (ok) {
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) bin[(size_t)y * cw + x] = coarse[(size_t)(y + y0) * w + x + x0] >= 128;
        fill_holes(bin, cw, ch, x0, y0, w, prob, base, flag, queue, trimap);
        ok = signed_dist(bin, cw, ch, sd);
    }
    bool colors = false;
    if (ok) {
        // the object's and the background's colors from the sure pixels, carried into the band
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) { // (what SAM leans toward is no sample of the background)
                size_t i = (size_t)y * cw + x;
                lab[i] = sd[i] > base ? 1 : (sd[i] < -base ? 0 : 255);
                if (lab[i] == 0 && prob && prob[(size_t)(y + y0) * w + x + x0] >= ROTO_LEAN) lab[i] = 255;
            }
        colors = fg_bg_colors(img, x0, y0, cw, ch, lab, F, B);
        if (colors && prob && edge_contrast(img, x0, y0, cw, ch, sd, base, ec) &&
            grow_lean(img, bin, cw, ch, x0, y0, w, prob, B, ec, ROTO_BLIND, queue, trimap)) {
            ok = signed_dist(bin, cw, ch, sd); // the edge moved: the distances and the colors again
            for (size_t i = 0; ok && i < cn; i++) lab[i] = sd[i] > base ? 1 : (sd[i] < -base ? 0 : 255);
            colors = ok && fg_bg_colors(img, x0, y0, cw, ch, lab, F, B);
        }
    }
    if (ok) {
        // the guided filter of the label: where the image's colors do not explain the edge, it stays between 0 and 1
        for (size_t i = 0; i < cn; i++) S[i] = bin[i] ? 1.0f : 0.0f;
        int r = (int)fminf(fmaxf(maxw / 4.0f, 2.0f), 16.0f);
        roto_guided_filter(img, x0, y0, cw, ch, S, r, 1e-3f);
        if (!edge_contrast(img, x0, y0, cw, ch, sd, base, ec))
            for (size_t i = 0; i < cn; i++) ec[i] = -1.0f;
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                size_t i = (size_t)y * cw + x;
                float d = sd[i];
                flag[i] = 0, lab[i] = SAYS_NOTHING;
                if (fabsf(d) > maxw) continue;
                bool f = S[i] > 0.04f && S[i] < 0.96f;
                size_t gi = (size_t)(y + y0) * w + x + x0;
                if (prob && prob[gi] > 0.1f && prob[gi] < 0.9f) f = true;
                if (coarse[gi] > 8 && coarse[gi] < 247) f = true; // a soft segmentation is unsure there
                if (colors) {
                    float resid, sep;
                    float a = project_alpha(img->p + gi * 3, F + i * 3, B + i * 3, &resid, &sep);
                    bool told = sep > 0.08f && resid < sep;
                    if (!f && told) f = d > 0 ? a < 0.85f : a > 0.15f;
                }
                if (ec[i] >= 0 && ec[i] < ROTO_BLIND) lab[i] = SAYS_BLIND;
                flag[i] = f && lab[i] != SAYS_BLIND; // (a blind edge: no growth through it)
            }
        // the band: everything within `base` of the edge, grown through the flagged pixels connected to it (8
        // neighbors) up to maxw; isolated flags (a texture away from the edge) stay known
        // INTO the object it grows at most 1.5 bands: the segmentation's inside is sure object (alpha 1). The criteria
        // above also fire inside clothes (SAM 2 unsure over dark shorts in front of a dark wardrobe, a texture the
        // guided filter does not explain), and a band grown 20 bands deep let ViTMatte show the background through the
        // shirt and the shorts (alpha 203..244, the tester's failure of 25/11/2026); 3 bands still left 3% of the shorts
        // under 250 on frame 1 (1.5: 0.4%). Strands and soft edges lie outside or within a few pixels of the mask's edge
        // (the scenes of tlender_tests key: the same SAD from 1.5 to 20 bands inward, within the GPU's noise).
        // Over a blind edge the band is only outside the mask (and its edge pixel): ViTMatte, given dark cloth over a
        // dark background as unknown, ramped over 15 px into the cloth.
        // Without SAM 2's probability the segmentation is the own one (GrabCut), whose inside is NOT sure: it overshoots
        // the hair and the soft edges, and the true edge lies deeper than 1.5 bands (the scenes without SAM: 48% of the
        // true edge covered, the own matting worse than the edge's softening; fix of 25/11/2026). There the band grows
        // inward up to maxw, as before the 1.5 limit.
        float inmax = prob ? 1.5f * base : maxw;
        int qh = 0, qt = 0;
        for (size_t i = 0; i < cn; i++)
            if (lab[i] == SAYS_BLIND ? sd[i] <= 1.0f && sd[i] >= -base : fabsf(sd[i]) <= base)
                unk[i] = 1, queue[qt++] = (int)i;
        while (qh < qt) {
            int i = queue[qh++];
            int x = i % cw, y = i / cw;
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    int nx = x + dx, ny = y + dy;
                    if (nx < 0 || ny < 0 || nx >= cw || ny >= ch) continue;
                    int j = ny * cw + nx;
                    if (unk[j] || !flag[j] || sd[j] > inmax) continue;
                    unk[j] = 1, queue[qt++] = j;
                }
        }
        // two pixels more around it (the transition's last fractions: a strand's faint sides), then into the trimap
        for (int pass = 0; pass < 2; pass++) {
            memcpy(flag, unk, cn);
            for (int y = 0; y < ch; y++)
                for (int x = 0; x < cw; x++) {
                    size_t i = (size_t)y * cw + x;
                    unk[i] = flag[i] || (x > 0 && flag[i - 1]) || (x + 1 < cw && flag[i + 1]) || (y > 0 && flag[i - cw]) ||
                             (y + 1 < ch && flag[i + cw]);
                }
        }
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                size_t i = (size_t)y * cw + x;
                if (unk[i] && !(lab[i] == SAYS_BLIND && sd[i] > 1.0f)) trimap[(size_t)(y + y0) * w + x + x0] = ROTO_TRI_UNKNOWN;
            }
    }
    free(bin), free(lab), free(unk), free(flag), free(sd), free(S), free(F), free(B), free(queue), free(ec);
    if (ok) stamp_pins(pins, w, h, trimap);
    return ok;
}

// --- The own matting ---------------------------------------------------------------------------------------------------------

static bool unknown_box(const uint8_t* trimap, int w, int h, int* bx0, int* by0, int* bx1, int* by1) {
    *bx0 = w, *by0 = h, *bx1 = -1, *by1 = -1;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++)
            if (trimap[(size_t)y * w + x] == ROTO_TRI_UNKNOWN) {
                if (x < *bx0) *bx0 = x;
                if (x > *bx1) *bx1 = x;
                if (y < *by0) *by0 = y;
                if (y > *by1) *by1 = y;
            }
    return *bx1 >= 0;
}

static void known_alpha(const uint8_t* trimap, size_t n, float* alpha) {
    for (size_t i = 0; i < n; i++) alpha[i] = trimap[i] == ROTO_TRI_FG ? 1.0f : (trimap[i] == ROTO_TRI_BG ? 0.0f : 0.5f);
}

bool roto_matte_own(const RotoRGB* img, const uint8_t* trimap, const uint8_t* prior, float* alpha) {
    int w = img->w, h = img->h;
    known_alpha(trimap, (size_t)w * h, alpha);
    int bx0, by0, bx1, by1;
    if (!unknown_box(trimap, w, h, &bx0, &by0, &bx1, &by1)) return true;
    int m = 24;
    int x0 = imax(bx0 - m, 0), y0 = imax(by0 - m, 0), x1 = imin(bx1 + m + 1, w), y1 = imin(by1 + m + 1, h);
    int cw = x1 - x0, ch = y1 - y0;
    size_t cn = (size_t)cw * ch;
    uint8_t* lab = malloc(cn);
    uint8_t* known = malloc(cn);
    float* F = malloc(sizeof(float) * cn * 3);
    float* B = malloc(sizeof(float) * cn * 3);
    float* a = malloc(sizeof(float) * cn);
    float* conf = malloc(sizeof(float) * cn);
    float* pr = malloc(sizeof(float) * cn);
    float* dk = malloc(sizeof(float) * cn);
    bool ok = lab && known && F && B && a && conf && pr && dk;
    if (ok) {
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                size_t i = (size_t)y * cw + x, gi = (size_t)(y + y0) * w + x + x0;
                uint8_t t = trimap[gi];
                lab[i] = t == ROTO_TRI_FG ? 1 : (t == ROTO_TRI_BG ? 0 : 255);
                known[i] = t != ROTO_TRI_UNKNOWN;
                // the prior: the segmentation (or the trimap's guess) softened along the image
                pr[i] = prior ? (float)prior[gi] / 255.0f : (t == ROTO_TRI_FG ? 1.0f : (t == ROTO_TRI_BG ? 0.0f : 0.5f));
            }
        roto_guided_filter(img, x0, y0, cw, ch, pr, 4, 1e-4f);
        edt(known, cw, ch, dk); // how far each pixel is from a known one
        if (fg_bg_colors(img, x0, y0, cw, ch, lab, F, B)) {
            // two rounds: the alpha by projection, then the colors again from the pixels the first round found sure
            // (the object's own colors reach into the band: hair is darker than the head's inside, and so on)
            for (int round = 0; round < 2; round++) {
                for (int y = 0; y < ch; y++)
                    for (int x = 0; x < cw; x++) {
                        size_t i = (size_t)y * cw + x, gi = (size_t)(y + y0) * w + x + x0;
                        if (trimap[gi] != ROTO_TRI_UNKNOWN) {
                            a[i] = trimap[gi] == ROTO_TRI_FG ? 1.0f : 0.0f, conf[i] = 1;
                            continue;
                        }
                        float resid, sep;
                        float v = clamp01(project_alpha(img->p + gi * 3, F + i * 3, B + i * 3, &resid, &sep));
                        // how much the colors can be trusted: F and B apart, I on the line between them, and near the
                        // known pixels the colors came from (deep inside a wide band they are a guess from far away)
                        float c = clamp01((sep - 0.04f) / 0.16f) * clamp01(1.0f - resid / (0.5f * sep + 1e-4f)) *
                                  expf(-dk[i] / 16.0f);
                        conf[i] = c;
                        a[i] = c * v + (1 - c) * pr[i];
                    }
                if (round == 0) {
                    for (size_t i = 0; i < cn; i++)
                        if (lab[i] == 255 && conf[i] > 0.5f) lab[i] = a[i] > 0.97f ? 1 : (a[i] < 0.03f ? 0 : 255);
                    if (!fg_bg_colors(img, x0, y0, cw, ch, lab, F, B)) break;
                }
            }
            // smoothed along the image (the guided filter keeps the strands, takes the speckles)
            roto_guided_filter(img, x0, y0, cw, ch, a, 2, 1e-4f);
        } else { // only one side known: the prior
            memcpy(a, pr, sizeof(float) * cn);
        }
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                size_t gi = (size_t)(y + y0) * w + x + x0;
                if (trimap[gi] == ROTO_TRI_UNKNOWN) alpha[gi] = clamp01(a[(size_t)y * cw + x]);
            }
    }
    free(lab), free(known), free(F), free(B), free(a), free(conf), free(pr), free(dk);
    return ok;
}

// --- ViTMatte ------------------------------------------------------------------------------------------------------------

struct RotoMatteNet {
    NnSession* sess;       // free shapes (a crop smaller than the tile)
    NnSession* fixed;      // the tile's shape (DirectML builds a much faster graph for fixed shapes), made on first use
    int fixed_side;
    bool hq, dml;
    char device[64], model[64], path[1200];
};
static RotoMatteNet* g_net;

static const MocapModelInfo* matte_model(bool hq) {
    const MocapModelInfo* b = mocap_model_find("matte-vitmatte-b");
    const MocapModelInfo* s = mocap_model_find("matte-vitmatte-s");
    if (hq && b && mocap_model_installed(b)) return b;
    if (s && mocap_model_installed(s)) return s;
    return NULL;
}

bool roto_matte_available(bool high_quality, char* why, size_t cap) {
    const MocapModelInfo* m = matte_model(high_quality);
    if (!m) {
        if (why) snprintf(why, cap, "%s", TR("ViTMatte não instalado: baixe em Preferências > IA > Modelos do recorte (key)."));
        return false;
    }
    return nn_runtime_available(why, cap);
}

static RotoMatteNet* net_open(const MocapModelInfo* m, bool cpu, char* err, size_t cap) {
    RotoMatteNet* n = calloc(1, sizeof *n);
    if (!n) return NULL;
    mocap_model_path(m, NULL, n->path, sizeof n->path);
    const char* env = getenv("TLENDER_NN_CPU");
    bool want_gpu = !cpu && !(env && env[0] == '1');
    n->sess = nn_open_file(n->path, want_gpu ? NN_DEVICE_GPU : NN_DEVICE_CPU, 0, err, cap);
    if (!n->sess && want_gpu) n->sess = nn_open_file(n->path, NN_DEVICE_CPU, 0, err, cap);
    if (!n->sess) {
        free(n);
        return NULL;
    }
    n->dml = nn_device(n->sess) == NN_DEVICE_GPU;
    n->hq = strcmp(m->id, "matte-vitmatte-b") == 0;
    snprintf(n->device, sizeof n->device, "%s", nn_device_name(n->sess));
    snprintf(n->model, sizeof n->model, "%s", n->hq ? "ViTMatte-B" : "ViTMatte-S");
    return n;
}

RotoMatteNet* roto_matte_get(bool high_quality, char* err, size_t cap) {
    const MocapModelInfo* m = matte_model(high_quality);
    if (!m) {
        roto_matte_available(high_quality, err, cap);
        return NULL;
    }
    if (g_net && g_net->hq != (strcmp(m->id, "matte-vitmatte-b") == 0)) roto_matte_release_all();
    if (!g_net) {
        if (!nn_runtime_load(NULL, err, cap)) return NULL;
        g_net = net_open(m, false, err, cap);
    }
    return g_net;
}

void roto_matte_release_all(void) {
    if (g_net) nn_close(g_net->sess), nn_close(g_net->fixed), free(g_net);
    g_net = NULL;
    free(s_last_tri);
    s_last_tri = NULL, s_last_w = s_last_h = 0;
}
const char* roto_matte_device(const RotoMatteNet* n) { return n ? n->device : ""; }
const char* roto_matte_model(const RotoMatteNet* n) { return n ? n->model : ""; }
const RotoMatteNet* roto_matte_loaded(void) { return g_net; }

// One crop through the network, as the official processor: tx, ty, tw, th in img (row 0 at the bottom); out tw * th
// (row 0 at the bottom). The DirectML session falls back to the CPU once if a run fails.
static bool run_crop(RotoMatteNet* n, const RotoRGB* img, const uint8_t* trimap, int tx, int ty, int tw, int th, float* out,
                     char* err, size_t cap) {
    int pw = (tw + 31) / 32 * 32, ph = (th + 31) / 32 * 32;
    size_t plane = (size_t)pw * ph;
    float* in = calloc(plane * 4, sizeof(float)); // the padding is zeros (the processor's pad)
    float* res = malloc(sizeof(float) * plane);
    if (!in || !res) {
        free(in), free(res);
        snprintf(err, cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    for (int r = 0; r < th; r++) { // network row r (from the top) = image row ty + th - 1 - r
        int iy = ty + th - 1 - r;
        for (int x = 0; x < tw; x++) {
            size_t gi = (size_t)iy * img->w + tx + x, o = (size_t)r * pw + x;
            const float* c = img->p + gi * 3;
            in[o] = (c[0] - 0.5f) / 0.5f, in[plane + o] = (c[1] - 0.5f) / 0.5f, in[2 * plane + o] = (c[2] - 0.5f) / 0.5f;
            in[3 * plane + o] = (float)trimap[gi] / 255.0f;
        }
    }
    NnTensor t = { "pixel_values", in, { 1, 4, ph, pw }, 4, NN_F32 };
    NnOutput o = { "alphas", res, plane, false, { 0 }, 0 };
    NnSession* use = n->sess;
    if (pw == ph && n->dml) { // a square tile: the session of that fixed shape
        if (n->fixed && n->fixed_side != pw) nn_close(n->fixed), n->fixed = NULL;
        if (!n->fixed) {
            char dims[128];
            snprintf(dims, sizeof dims, "batch_size=1,num_channels=4,height=%d,width=%d", ph, pw);
            n->fixed = nn_open_fixed(n->path, NN_DEVICE_GPU, 0, dims, 0, err, cap);
            n->fixed_side = pw;
        }
        if (n->fixed) use = n->fixed;
    }
    bool ok = use && nn_run(use, &t, 1, &o, 1, err, cap);
    if (!ok && n->dml) { // a DirectML that cannot run it: the CPU from now on
        nn_close(n->sess), nn_close(n->fixed);
        n->fixed = NULL;
        n->sess = nn_open_file(n->path, NN_DEVICE_CPU, 0, err, cap);
        n->dml = false;
        if (n->sess) {
            snprintf(n->device, sizeof n->device, "%s", nn_device_name(n->sess));
            ok = nn_run(n->sess, &t, 1, &o, 1, err, cap);
        }
    }
    if (ok)
        for (int r = 0; r < th; r++)
            for (int x = 0; x < tw; x++) out[(size_t)(th - 1 - r) * tw + x] = res[(size_t)r * pw + x];
    free(in), free(res);
    return ok;
}

bool roto_matte_vitmatte_raw(RotoMatteNet* n, const RotoRGB* img, const uint8_t* trimap, float* alpha, char* err,
                             size_t cap) {
    if (!n || !n->sess) {
        snprintf(err, cap, "%s", TR("ViTMatte não carregado."));
        return false;
    }
    return run_crop(n, img, trimap, 0, 0, img->w, img->h, alpha, err, cap);
}

// The tiles' starts along one side: [lo, hi) covered by tiles of `t` overlapping by at least `ov`.
static int tile_starts(int lo, int hi, int t, int ov, int* out, int cap) {
    int len = hi - lo;
    if (len <= t) {
        out[0] = lo;
        return 1;
    }
    int k = (int)ceilf((float)(len - ov) / (float)(t - ov));
    int n = 0;
    for (int i = 0; i < k && n < cap; i++) out[n++] = lo + (int)lrintf((float)i * (float)(len - t) / (float)(k - 1));
    return n;
}

bool roto_matte_vitmatte(RotoMatteNet* n, const RotoRGB* img, const uint8_t* trimap, const RotoMatteParams* pp,
                         float* alpha, char* err, size_t cap) {
    RotoMatteParams def;
    if (!pp) roto_matte_params_default(&def), pp = &def;
    int w = img->w, h = img->h;
    known_alpha(trimap, (size_t)w * h, alpha);
    int bx0, by0, bx1, by1;
    if (!unknown_box(trimap, w, h, &bx0, &by0, &bx1, &by1)) return true;
    if (!n || !n->sess) {
        snprintf(err, cap, "%s", TR("ViTMatte não carregado."));
        return false;
    }
    // the crop: the band with context around it. The network needs to see the object whole and the background around
    // it: on a fur ball cropped tight (64 px around the band) it took the strands for background, with 0.8 of the
    // band's size around it they came back as with the whole frame (PyTorch, the same weights, 25/11/2026)
    int ctx = imax(64, (int)(0.8f * (float)imax(bx1 - bx0 + 1, by1 - by0 + 1)));
    int x0 = imax(bx0 - ctx, 0), y0 = imax(by0 - ctx, 0), x1 = imin(bx1 + ctx + 1, w), y1 = imin(by1 + ctx + 1, h);
    int T = pp->tile >= 256 ? pp->tile / 32 * 32 : 1024, ov = T / 4;
    // a side shorter than the tile grows to it when the frame allows (more context, and every run the same shape)
    if (x1 - x0 < T && w >= T) {
        int c = (x0 + x1) / 2;
        x0 = imin(imax(c - T / 2, 0), w - T), x1 = x0 + T;
    }
    if (y1 - y0 < T && h >= T) {
        int c = (y0 + y1) / 2;
        y0 = imin(imax(c - T / 2, 0), h - T), y1 = y0 + T;
    }
    int xs[64], ys[64];
    int nx = tile_starts(x0, x1, T, ov, xs, 64), ny = tile_starts(y0, y1, T, ov, ys, 64);
    int cw = x1 - x0, ch = y1 - y0;
    float* acc = calloc((size_t)cw * ch, sizeof(float));
    float* wsum = calloc((size_t)cw * ch, sizeof(float));
    float* tile = malloc(sizeof(float) * (size_t)imin(T, cw) * imin(T, ch));
    bool ok = acc && wsum && tile;
    if (!ok) snprintf(err, cap, "%s", TR("Memória insuficiente."));
    for (int ty = 0; ok && ty < ny; ty++)
        for (int tx = 0; ok && tx < nx; tx++) {
            int sx = xs[tx], sy = ys[ty], tw = imin(T, x1 - sx), th = imin(T, y1 - sy);
            bool any = false; // only the tiles with unknown pixels
            for (int y = sy; y < sy + th && !any; y++)
                for (int x = sx; x < sx + tw; x++)
                    if (trimap[(size_t)y * w + x] == ROTO_TRI_UNKNOWN) {
                        any = true;
                        break;
                    }
            if (!any) continue;
            ok = run_crop(n, img, trimap, sx, sy, tw, th, tile, err, cap);
            if (!ok) break;
            // the weight ramps down over the overlap at the tile's inner sides (the crop's sides keep 1)
            float ramp = (float)ov * 0.5f;
            for (int y = 0; y < th; y++) {
                float wy = 1;
                if (sy > y0) wy = fminf(wy, ((float)y + 0.5f) / ramp);
                if (sy + th < y1) wy = fminf(wy, ((float)(th - y) - 0.5f) / ramp);
                for (int x = 0; x < tw; x++) {
                    float wx = wy;
                    if (sx > x0) wx = fminf(wx, ((float)x + 0.5f) / ramp);
                    if (sx + tw < x1) wx = fminf(wx, ((float)(tw - x) - 0.5f) / ramp);
                    if (wx <= 0) wx = 1e-4f;
                    if (wx > 1) wx = 1;
                    size_t c = (size_t)(y + sy - y0) * cw + x + sx - x0;
                    acc[c] += tile[(size_t)y * tw + x] * wx, wsum[c] += wx;
                }
            }
        }
    if (ok)
        for (int y = 0; y < ch; y++)
            for (int x = 0; x < cw; x++) {
                size_t gi = (size_t)(y + y0) * w + x + x0, c = (size_t)y * cw + x;
                if (trimap[gi] == ROTO_TRI_UNKNOWN && wsum[c] > 0) alpha[gi] = clamp01(acc[c] / wsum[c]);
            }
    free(acc), free(wsum), free(tile);
    return ok;
}

// --- The chain ---------------------------------------------------------------------------------------------------------------

// The screen's help (roto_cutout.h): its color (given or from the background), the local background estimated under
// the matting's alpha, the chroma alpha mixed into the unknown band with weight `weight` (screen_weight, or less).
static bool screen_help(const RotoRGB* img, const uint8_t* tri, const RotoMatteParams* pp, float weight, float* alpha) {
    size_t n = (size_t)img->w * img->h;
    float S[3] = { pp->screen_rgb[0], pp->screen_rgb[1], pp->screen_rgb[2] };
    if (S[0] < 0) roto_screen_color(img, alpha, pp->screen, S);
    float* fg = malloc(sizeof(float) * n * 3);
    float* bg = malloc(sizeof(float) * n * 3);
    bool ok = fg && bg && roto_foreground(img, alpha, fg, bg);
    if (ok) roto_screen_alpha(img, tri, bg, pp->screen, S, weight, alpha);
    free(fg), free(bg);
    return ok;
}

bool roto_matte_frame(const RotoRGB* img, const uint8_t* coarse, const float* prob, const RotoSeedPx* pins,
                      const RotoMatteParams* pp, const RotoAutoParams* ap, uint16_t* out, char* err, size_t cap) {
    return roto_matte_frame_tri(img, coarse, prob, pins, pp, ap, NULL, out, err, cap);
}

bool roto_matte_frame_tri(const RotoRGB* img, const uint8_t* coarse, const float* prob, const RotoSeedPx* pins,
                          const RotoMatteParams* pp, const RotoAutoParams* ap, const uint8_t* tri_in, uint16_t* out,
                          char* err, size_t cap) {
    RotoMatteParams def;
    if (!pp) roto_matte_params_default(&def), pp = &def;
    int w = img->w, h = img->h;
    size_t n = (size_t)w * h;
    memset(&s_report, 0, sizeof s_report);
    if (pp->matting == ROTO_MATTING_EDGE) {
        uint8_t* a = malloc(n);
        if (!a) return false;
        memcpy(a, coarse, n);
        double t0 = tl_time_seconds();
        bool ok = roto_auto_soften(img, ap, a);
        for (size_t i = 0; ok && i < n; i++) out[i] = (uint16_t)(a[i] * 257u);
        free(a);
        s_report.matting = ROTO_MATTING_EDGE, s_report.t_matting = tl_time_seconds() - t0;
        return ok;
    }
    uint8_t* tri = malloc(n);
    float* alpha = malloc(sizeof(float) * n);
    if (!tri || !alpha) {
        free(tri), free(alpha);
        snprintf(err, cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    // who mattes first: the trimap depends on it (ViTMatte reads a wide band well; the own matting a narrow one)
    char why[512] = "";
    RotoMatteNet* net = NULL;
    if (pp->matting != ROTO_MATTING_OWN) {
        net = roto_matte_available(pp->high_quality, why, sizeof why) ? roto_matte_get(pp->high_quality, why, sizeof why) : NULL;
        if (!net && pp->matting == ROTO_MATTING_VITMATTE) {
            snprintf(err, cap, "%s", why);
            free(tri), free(alpha);
            return false;
        }
    }
    RotoMatteParams own = *pp;
    if (own.detail > 8.0f) own.detail = 8.0f;
    double t0 = tl_time_seconds();
    bool ok;
    if (net && tri_in) { // made ahead (on another thread, while the network ran on the frame before)
        memcpy(tri, tri_in, n);
        ok = true;
    } else {
        ok = roto_trimap(img, coarse, prob, pins, net ? pp : &own, tri);
    }
    double t1 = tl_time_seconds();
    s_report.t_trimap = t1 - t0;
    int used = ROTO_MATTING_OWN;
    if (ok && net) {
        ok = roto_matte_vitmatte(net, img, tri, pp, alpha, why, sizeof why);
        if (ok) {
            used = ROTO_MATTING_VITMATTE;
            snprintf(s_report.device, sizeof s_report.device, "%s · %s", roto_matte_model(net), roto_matte_device(net));
        } else if (pp->matting == ROTO_MATTING_AUTO) { // auto: the own one (its narrower trimap), and why
            ok = roto_trimap(img, coarse, prob, pins, &own, tri);
        } else {
            snprintf(err, cap, "%s", why);
        }
    }
    if (used != ROTO_MATTING_VITMATTE && why[0]) snprintf(s_report.note, sizeof s_report.note, "%s", why);
    long unk = 0;
    for (size_t i = 0; i < n; i++) unk += tri[i] == ROTO_TRI_UNKNOWN;
    if (ok) keep_trimap(tri, w, h);
    s_report.unknown = n ? (float)unk / (float)n : 0;
    if (ok && used == ROTO_MATTING_OWN) ok = roto_matte_own(img, tri, coarse, alpha);
    // the own matting without SAM 2 (its deep band, roto_trimap) is already close to what the chroma says: at the full
    // weight the chroma made it worse (A2 scenes: SAD 0.80 -> 0.90 green, 0.77 -> 0.87 blue), at half 0.79 / 0.76
    // (decision of 25/11/2026: the screen must not make it worse; ViTMatte and SAM's path keep the full weight)
    float sw = pp->screen_weight * (used == ROTO_MATTING_OWN && !prob ? 0.5f : 1.0f);
    if (ok && pp->screen != ROTO_SCREEN_NONE) ok = screen_help(img, tri, pp, sw, alpha);
    if (ok)
        for (size_t i = 0; i < n; i++) out[i] = (uint16_t)lrintf(clamp01(alpha[i]) * 65535.0f);
    s_report.matting = used;
    s_report.t_matting = tl_time_seconds() - t1;
    free(tri), free(alpha);
    if (!ok && !err[0]) snprintf(err, cap, "%s", TR("Memória insuficiente."));
    return ok;
}

// --- Quality --------------------------------------------------------------------------------------------------------------------

// The gradient magnitude by derivatives of a Gaussian (sigma 1.4, as the benchmarks' code), w * h.
static bool grad_mag(const float* a, int w, int h, float* out) {
    const float sigma = 1.4f;
    int r = (int)ceilf(3.0f * sigma);
    float g[32], dg[32];
    float sum = 0;
    for (int i = -r; i <= r; i++) g[i + r] = expf(-(float)(i * i) / (2 * sigma * sigma)), sum += g[i + r];
    float dsum = 0;
    for (int i = -r; i <= r; i++) {
        g[i + r] /= sum;
        dg[i + r] = -(float)i * g[i + r] / (sigma * sigma);
        dsum += fabsf(dg[i + r]);
    }
    for (int i = 0; i <= 2 * r; i++) dg[i] /= dsum * 0.5f;
    size_t n = (size_t)w * h;
    float* t = malloc(sizeof(float) * n * 3);
    if (!t) return false;
    float *gx = t, *gy = t + n, *tmp = t + 2 * n;
    // gx = d/dx then smooth y; gy = smooth x then d/dy (clamped borders)
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float sx = 0, sg = 0;
            for (int k = -r; k <= r; k++) {
                float v = a[(size_t)y * w + imin(imax(x + k, 0), w - 1)];
                sx += v * dg[k + r], sg += v * g[k + r];
            }
            gx[(size_t)y * w + x] = sx, tmp[(size_t)y * w + x] = sg;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float s1 = 0, s2 = 0;
            for (int k = -r; k <= r; k++) {
                size_t j = (size_t)imin(imax(y + k, 0), h - 1) * w + x;
                s1 += gx[j] * g[k + r], s2 += tmp[j] * dg[k + r];
            }
            out[(size_t)y * w + x] = sqrtf(s1 * s1 + s2 * s2);
            (void)gy;
        }
    free(t);
    return true;
}

void roto_matte_error(const float* alpha, const float* truth, int w, int h, const uint8_t* mask, RotoMatteError* e) {
    memset(e, 0, sizeof *e);
    size_t n = (size_t)w * h;
    double sad = 0, se = 0;
    long cnt = 0;
    for (size_t i = 0; i < n; i++) {
        if (mask && !mask[i]) continue;
        double d = (double)alpha[i] - truth[i];
        sad += fabs(d), se += d * d, cnt++;
    }
    e->sad = sad / 1000.0, e->mse = cnt ? se / (double)cnt : 0, e->pixels = cnt;
    float* ga = malloc(sizeof(float) * n);
    float* gt = malloc(sizeof(float) * n);
    if (ga && gt && grad_mag(alpha, w, h, ga) && grad_mag(truth, w, h, gt)) {
        double g = 0;
        for (size_t i = 0; i < n; i++) {
            if (mask && !mask[i]) continue;
            double d = (double)ga[i] - gt[i];
            g += d * d;
        }
        e->grad = g / 1000.0;
    }
    free(ga), free(gt);
}

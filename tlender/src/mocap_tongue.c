// The tongue of the video mocap's face: see mocap_tongue.h.
#include "mocap_tongue.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// MediaPipe's face mesh: the inner lip ring, and the lower lip's inner and outer lines (in step, corner to corner)
static const int16_t k_inner[] = { 78, 191, 80, 81, 82, 13, 312, 311, 310, 415, 308, 324, 318, 402, 317, 14, 87, 178, 88, 95 };
static const int16_t k_low_in[] = { 78, 95, 88, 178, 87, 14, 317, 402, 318, 324, 308 };
static const int16_t k_low_out[] = { 61, 146, 91, 181, 84, 17, 314, 405, 321, 375, 291 };
#define NLOW 11

static bool inside(const float (*p)[2], int n, float x, float y) {
    bool in = false;
    for (int i = 0, j = n - 1; i < n; j = i++)
        if ((p[i][1] > y) != (p[j][1] > y) && x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0]) in = !in;
    return in;
}

typedef struct Px {
    float y, r, sat;
} Px;

static Px pixel(const MocapImage* im, int x, int y) {
    const uint8_t* q = im->px + (size_t)y * im->stride + (size_t)x * im->channels;
    float R = q[0], G = q[1], B = q[2], mx = fmaxf(R, fmaxf(G, B)), mn = fminf(R, fminf(G, B));
    Px o = { 0.299f * R + 0.587f * G + 0.114f * B, R / (R + G + B + 1.0f), mx > 1 ? (mx - mn) / mx : 0 };
    return o;
}

// The polygon's pixels through fn (the bounding box, clipped to the image)
typedef void (*PxFn)(const Px* p, void* user);
static int each_inside(const MocapImage* im, const float (*poly)[2], int n, PxFn fn, void* user) {
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < n; i++) x0 = fminf(x0, poly[i][0]), x1 = fmaxf(x1, poly[i][0]), y0 = fminf(y0, poly[i][1]), y1 = fmaxf(y1, poly[i][1]);
    int ix0 = (int)fmaxf(0, floorf(x0)), ix1 = (int)fminf((float)im->w - 1, ceilf(x1));
    int iy0 = (int)fmaxf(0, floorf(y0)), iy1 = (int)fminf((float)im->h - 1, ceilf(y1));
    int cnt = 0;
    for (int y = iy0; y <= iy1; y++)
        for (int x = ix0; x <= ix1; x++)
            if (inside(poly, n, x + 0.5f, y + 0.5f)) {
                Px p = pixel(im, x, y);
                fn(&p, user);
                cnt++;
            }
    return cnt;
}

typedef struct Acc {
    float sy, sr;
    int n, pink, dark, teeth;
    float skin_y, skin_r;
} Acc;

static void acc_skin(const Px* p, void* u) {
    Acc* a = u;
    a->sy += p->y, a->sr += p->r, a->n++;
}
// The opening: the light pink of a tongue that comes forward (the cavity is dark, the teeth white: less red than skin)
static void acc_inner(const Px* p, void* u) {
    Acc* a = u;
    a->n++;
    if (p->y > 0.7f * a->skin_y && p->r > a->skin_r - 0.015f) a->pink++;
}
// Around the lower lip, outside it: skin, unless the tongue hangs over it (redder than skin)
static void acc_ring(const Px* p, void* u) {
    Acc* a = u;
    a->n++;
    if (p->r > a->skin_r + 0.035f) a->pink++;
}

bool mf_tongue_measure(const MocapImage* im, const MocapFace2D* f, MfTongueFeat* out) {
    memset(out, 0, sizeof *out);
    if (!im || !im->px || im->channels < 3 || !f) return false;
    const float(*lm)[3] = f->lm;
    float mw = hypotf(lm[61][0] - lm[291][0], lm[61][1] - lm[291][1]);
    if (mw < 8.0f) return false;
    for (int i = 0; i < (int)(sizeof k_inner / sizeof k_inner[0]); i++)
        if (lm[k_inner[i]][0] < 0 || lm[k_inner[i]][1] < 0 || lm[k_inner[i]][0] >= im->w || lm[k_inner[i]][1] >= im->h) return false;
    // the skin: two discs on the cheeks
    Acc sk = { 0 };
    float rad = 0.12f * mw;
    for (int c = 0; c < 2; c++) {
        const float* q = lm[c ? 280 : 50];
        float disc[12][2];
        for (int k = 0; k < 12; k++) disc[k][0] = q[0] + rad * cosf(k * 0.5236f), disc[k][1] = q[1] + rad * sinf(k * 0.5236f);
        each_inside(im, (const float (*)[2])disc, 12, acc_skin, &sk);
    }
    if (sk.n < 4) return false;
    float skin_y = sk.sy / sk.n, skin_r = sk.sr / sk.n;
    // the opening
    float poly[24][2];
    int ni = (int)(sizeof k_inner / sizeof k_inner[0]);
    for (int i = 0; i < ni; i++) poly[i][0] = lm[k_inner[i]][0], poly[i][1] = lm[k_inner[i]][1];
    Acc in = { 0 };
    in.skin_y = skin_y, in.skin_r = skin_r;
    each_inside(im, (const float (*)[2])poly, ni, acc_inner, &in);
    out->open = hypotf(lm[13][0] - lm[14][0], lm[13][1] - lm[14][1]) / mw;
    out->inner_area = in.n / (mw * mw);
    out->inner_pink = in.n > 0 ? (float)in.pink / in.n : 0.0f;
    // the ring outside the lower lip: its outer line and the same line 1.4 times farther from the mouth's center
    float cx = 0, cy = 0;
    for (int i = 0; i < NLOW; i++) cx += lm[k_low_out[i]][0], cy += lm[k_low_out[i]][1];
    static const int16_t k_up_out[] = { 185, 40, 39, 37, 0, 267, 269, 270, 409 };
    for (int i = 0; i < 9; i++) cx += lm[k_up_out[i]][0], cy += lm[k_up_out[i]][1];
    cx /= (NLOW + 9), cy /= (NLOW + 9);
    float ring[2 * NLOW][2];
    for (int i = 0; i < NLOW; i++) {
        const float* b = lm[k_low_out[i]];
        ring[i][0] = b[0], ring[i][1] = b[1];
        ring[2 * NLOW - 1 - i][0] = cx + 1.4f * (b[0] - cx), ring[2 * NLOW - 1 - i][1] = cy + 1.4f * (b[1] - cy);
    }
    Acc rg = { 0 };
    rg.skin_y = skin_y, rg.skin_r = skin_r;
    each_inside(im, (const float (*)[2])ring, 2 * NLOW, acc_ring, &rg);
    out->ring_pink = rg.n > 0 ? (float)rg.pink / rg.n : 0.0f;
    out->ok = true;
    return true;
}

static float smooth01(float x, float a, float b) {
    float t = (x - a) / (b - a);
    t = t < 0 ? 0 : (t > 1 ? 1 : t);
    return t * t * (3 - 2 * t);
}

// Tuned on a webcam take of the user's (1080p, the tongue out forward and to the sides, and inside a wide open mouth):
// the opening full of light pink, or tongue-red around the lower lip, with the mouth open.
void mf_tongue_solve(const MfTongueFeat* ft, int n, float* t) {
    for (int i = 0; i < n; i++) {
        t[i] = 0.0f;
        if (!ft[i].ok) continue;
        float v = fmaxf((ft[i].inner_pink - 0.35f) / 0.2f, (ft[i].ring_pink - 0.12f) / 0.12f);
        v = (v < 0 ? 0 : (v > 1 ? 1 : v)) * smooth01(ft[i].open, 0.35f, 0.55f);
        t[i] = v;
    }
    // a lone frame is noise: the median of three
    float* c = malloc(sizeof(float) * (size_t)(n > 0 ? n : 1));
    if (!c) return;
    memcpy(c, t, sizeof(float) * (size_t)n);
    for (int i = 1; i + 1 < n; i++) {
        float a = c[i - 1], b = c[i], d = c[i + 1];
        t[i] = fmaxf(fminf(a, b), fminf(fmaxf(a, b), d));
    }
    free(c);
}

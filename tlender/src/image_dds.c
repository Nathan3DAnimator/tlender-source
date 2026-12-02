// DirectDraw Surface in (image_read.h): the top mip level of the first face or array slice. Block compressed BC1 to BC7
// (BC6H as floats), and the uncompressed layouts: legacy pixel formats by their bit masks (RGB, luminance, alpha) and
// the D3D9 / DXGI formats of 8, 16 and 32-bit channels, half and float. The BCn arithmetic follows the formats' D3D
// specification (the partition and anchor tables are its data).
#include "image_read.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }

// ---------------------------------------------------------------------------
// BC1 - BC5
// ---------------------------------------------------------------------------

static void color_block(const uint8_t* b, uint8_t out[64], bool only4, bool bc1_alpha) {
    unsigned c0 = le16(b), c1 = le16(b + 2);
    unsigned r0 = c0 >> 11 & 31, g0 = c0 >> 5 & 63, b0 = c0 & 31, r1 = c1 >> 11 & 31, g1 = c1 >> 5 & 63, b1 = c1 & 31;
    uint8_t ref[4][4];
    ref[0][0] = (uint8_t)((r0 * 527 + 23) >> 6), ref[0][1] = (uint8_t)((g0 * 259 + 33) >> 6), ref[0][2] = (uint8_t)((b0 * 527 + 23) >> 6);
    ref[1][0] = (uint8_t)((r1 * 527 + 23) >> 6), ref[1][1] = (uint8_t)((g1 * 259 + 33) >> 6), ref[1][2] = (uint8_t)((b1 * 527 + 23) >> 6);
    ref[0][3] = ref[1][3] = ref[2][3] = ref[3][3] = 255;
    if (c0 > c1 || only4) { // thirds (rounded on the 5 / 6-bit values scaled to 8 bits)
        ref[2][0] = (uint8_t)(((2 * r0 + r1) * 351 + 61) >> 7), ref[2][1] = (uint8_t)(((2 * g0 + g1) * 2763 + 1039) >> 11);
        ref[2][2] = (uint8_t)(((2 * b0 + b1) * 351 + 61) >> 7);
        ref[3][0] = (uint8_t)(((r0 + 2 * r1) * 351 + 61) >> 7), ref[3][1] = (uint8_t)(((g0 + 2 * g1) * 2763 + 1039) >> 11);
        ref[3][2] = (uint8_t)(((b0 + 2 * b1) * 351 + 61) >> 7);
    } else { // the half and transparent black
        ref[2][0] = (uint8_t)(((r0 + r1) * 1053 + 125) >> 8), ref[2][1] = (uint8_t)(((g0 + g1) * 4145 + 1019) >> 11);
        ref[2][2] = (uint8_t)(((b0 + b1) * 1053 + 125) >> 8);
        ref[3][0] = ref[3][1] = ref[3][2] = 0;
        ref[3][3] = bc1_alpha ? 0 : 255;
    }
    uint32_t idx = le32(b + 4);
    for (int i = 0; i < 16; i++, idx >>= 2) memcpy(out + i * 4, ref[idx & 3], 4);
}

// The 3-bit interpolated block of BC3's alpha, BC4 and BC5 (out: one byte every `stride`).
static void smooth_block(const uint8_t* b, uint8_t* out, int stride) {
    uint8_t a[8];
    a[0] = b[0], a[1] = b[1];
    if (a[0] > a[1])
        for (int k = 1; k < 7; k++) a[k + 1] = (uint8_t)(((7 - k) * a[0] + k * a[1]) / 7);
    else {
        for (int k = 1; k < 5; k++) a[k + 1] = (uint8_t)(((5 - k) * a[0] + k * a[1]) / 5);
        a[6] = 0, a[7] = 255;
    }
    uint64_t idx = 0;
    for (int k = 0; k < 6; k++) idx |= (uint64_t)b[2 + k] << (8 * k);
    for (int i = 0; i < 16; i++, idx >>= 3) out[i * stride] = a[idx & 7];
}

// Signed BC4 (snorm8 endpoints): mapped to 0..1 as x * 0.5 + 0.5.
static void smooth_block_signed(const uint8_t* b, uint8_t* out, int stride) {
    float a[8];
    int e0 = (int8_t)b[0], e1 = (int8_t)b[1];
    if (e0 == -128) e0 = -127;
    if (e1 == -128) e1 = -127;
    a[0] = e0 / 127.0f, a[1] = e1 / 127.0f;
    if (e0 > e1)
        for (int k = 1; k < 7; k++) a[k + 1] = ((7 - k) * a[0] + k * a[1]) / 7.0f;
    else {
        for (int k = 1; k < 5; k++) a[k + 1] = ((5 - k) * a[0] + k * a[1]) / 5.0f;
        a[6] = -1.0f, a[7] = 1.0f;
    }
    uint64_t idx = 0;
    for (int k = 0; k < 6; k++) idx |= (uint64_t)b[2 + k] << (8 * k);
    for (int i = 0; i < 16; i++, idx >>= 3) out[i * stride] = (uint8_t)((a[idx & 7] * 0.5f + 0.5f) * 255.0f + 0.5f);
}

void bc1_block(const uint8_t* b, uint8_t out[64], bool bc1_alpha) { color_block(b, out, false, bc1_alpha); }

void bc2_block(const uint8_t* b, uint8_t out[64]) {
    color_block(b + 8, out, true, false);
    for (int i = 0; i < 16; i++) out[i * 4 + 3] = (uint8_t)(((b[i / 2] >> (4 * (i & 1))) & 15) * 17);
}

void bc3_block(const uint8_t* b, uint8_t out[64]) {
    color_block(b + 8, out, true, false);
    smooth_block(b, out + 3, 4);
}

void bc4_block(const uint8_t* b, uint8_t out[16], bool is_signed) {
    if (is_signed) smooth_block_signed(b, out, 1);
    else smooth_block(b, out, 1);
}

// ---------------------------------------------------------------------------
// BPTC: the partitions (a subset digit per texel) and anchors (texels whose index has one bit less)
// ---------------------------------------------------------------------------

typedef struct Part {
    const char* s;
    uint16_t anchors;
} Part;

static const Part P2[64] = {
#include "image_dds_p2.inc"
};
static const Part P3[64] = {
#include "image_dds_p3.inc"
};

static const int W2[4] = { 0, 21, 43, 64 };
static const int W3[8] = { 0, 9, 18, 27, 37, 46, 55, 64 };
static const int W4[16] = { 0, 4, 9, 13, 17, 21, 26, 30, 34, 38, 43, 47, 51, 55, 60, 64 };

static const int* weights(int bits) { return bits == 2 ? W2 : bits == 3 ? W3 : W4; }

typedef struct Bits {
    const uint8_t* b;
    int at;
} Bits;

static unsigned bits(Bits* s, int n) {
    unsigned v = 0;
    for (int k = 0; k < n; k++, s->at++) v |= (unsigned)((s->b[s->at >> 3] >> (s->at & 7)) & 1) << k;
    return v;
}

// ---------------------------------------------------------------------------
// BC7
// ---------------------------------------------------------------------------

typedef struct Bc7Mode {
    int ns, pb, rb, isb, cb, ab, epb, spb, ib, ib2;
} Bc7Mode;

static const Bc7Mode BC7_MODES[8] = {
    { 3, 4, 0, 0, 4, 0, 1, 0, 3, 0 }, { 2, 6, 0, 0, 6, 0, 0, 1, 3, 0 }, { 3, 6, 0, 0, 5, 0, 0, 0, 2, 0 },
    { 2, 6, 0, 0, 7, 0, 1, 0, 2, 0 }, { 1, 0, 2, 1, 5, 6, 0, 0, 2, 3 }, { 1, 0, 2, 0, 7, 8, 0, 0, 2, 2 },
    { 1, 0, 0, 0, 7, 7, 1, 0, 4, 0 }, { 2, 6, 0, 0, 5, 5, 1, 0, 2, 0 },
};

static int expand_bits(int v, int n) { return n >= 8 ? v : (v << (8 - n)) | (v >> (2 * n - 8)); }

void bc7_block(const uint8_t* b, uint8_t out[64]) {
    int mode = 0;
    while (mode < 8 && !((b[0] >> mode) & 1)) mode++;
    if (mode == 8) { // reserved: transparent black (the spec's answer)
        memset(out, 0, 64);
        return;
    }
    const Bc7Mode* m = &BC7_MODES[mode];
    Bits s = { b, mode + 1 };
    int part = (int)bits(&s, m->pb), rot = (int)bits(&s, m->rb), isb = (int)bits(&s, m->isb);
    int ep[6][4]; // endpoints: subset * 2 + 0 / 1, RGBA
    int ne = m->ns * 2;
    for (int c = 0; c < 3; c++)
        for (int e = 0; e < ne; e++) ep[e][c] = (int)bits(&s, m->cb);
    for (int e = 0; e < ne; e++) ep[e][3] = m->ab ? (int)bits(&s, m->ab) : 255;
    int cb = m->cb, ab = m->ab;
    if (m->epb) { // a p-bit per endpoint
        for (int e = 0; e < ne; e++) {
            int p = (int)bits(&s, 1);
            for (int c = 0; c < 3; c++) ep[e][c] = ep[e][c] << 1 | p;
            if (ab) ep[e][3] = ep[e][3] << 1 | p;
        }
        cb++;
        if (ab) ab++;
    } else if (m->spb) { // a shared p-bit per subset
        for (int sub = 0; sub < m->ns; sub++) {
            int p = (int)bits(&s, 1);
            for (int e = sub * 2; e < sub * 2 + 2; e++)
                for (int c = 0; c < 3; c++) ep[e][c] = ep[e][c] << 1 | p;
        }
        cb++;
    }
    for (int e = 0; e < ne; e++) {
        for (int c = 0; c < 3; c++) ep[e][c] = expand_bits(ep[e][c], cb);
        if (ab) ep[e][3] = expand_bits(ep[e][3], ab);
    }
    const Part* pt = m->ns == 2 ? &P2[part] : m->ns == 3 ? &P3[part] : NULL;
    int idx[16], idx2[16];
    for (int i = 0; i < 16; i++) {
        bool anchor = i == 0 || (pt && (pt->anchors >> i & 1));
        idx[i] = (int)bits(&s, m->ib - (anchor ? 1 : 0));
    }
    if (m->ib2)
        for (int i = 0; i < 16; i++) idx2[i] = (int)bits(&s, m->ib2 - (i == 0 ? 1 : 0));
    for (int i = 0; i < 16; i++) {
        int sub = pt ? pt->s[i] - '0' : 0;
        const int* e0 = ep[sub * 2];
        const int* e1 = ep[sub * 2 + 1];
        int ci = idx[i], cbits = m->ib, ai = idx[i], abits = m->ib;
        if (m->ib2) {
            if (isb) ci = idx2[i], cbits = m->ib2, ai = idx[i], abits = m->ib;
            else ci = idx[i], cbits = m->ib, ai = idx2[i], abits = m->ib2;
        }
        int wc = weights(cbits)[ci], wa = weights(abits)[ai];
        uint8_t* o = out + i * 4;
        for (int c = 0; c < 3; c++) o[c] = (uint8_t)(((64 - wc) * e0[c] + wc * e1[c] + 32) >> 6);
        o[3] = (uint8_t)(((64 - wa) * e0[3] + wa * e1[3] + 32) >> 6);
        if (rot) {
            uint8_t t = o[3];
            o[3] = o[rot - 1];
            o[rot - 1] = t;
        }
    }
}

// ---------------------------------------------------------------------------
// BC6H
// ---------------------------------------------------------------------------

// The 14 modes: their 2 or 5-bit codes, whether the endpoints after the first are deltas, the subsets, the endpoint
// bits and the deltas' bits per channel, and where every header bit goes (the specification's bit layout): one field
// per token "<channel><endpoint>:<count>:<shift>[r]" (channels r, g, b, d = the partition; r: the bits reversed).
typedef struct Bc6Mode {
    unsigned code;
    int code_bits, transformed, ns, epb, db[3];
    const char* layout;
} Bc6Mode;

static const Bc6Mode BC6_MODES[14] = {
    { 0x00, 2, 1, 2, 10, { 5, 5, 5 }, "g2:1:4 b2:1:4 b3:1:4 r0:10:0 g0:10:0 b0:10:0 r1:5:0 g3:1:4 g2:4:0 g1:5:0 b3:1:0 g3:4:0 b1:5:0 b3:1:1 b2:4:0 r2:5:0 b3:1:2 r3:5:0 b3:1:3 d0:5:0" },
    { 0x01, 2, 1, 2, 7, { 6, 6, 6 }, "g2:1:5 g3:1:4 g3:1:5 r0:7:0 b3:1:0 b3:1:1 b2:1:4 g0:7:0 b2:1:5 b3:1:2 g2:1:4 b0:7:0 b3:1:3 b3:1:5 b3:1:4 r1:6:0 g2:4:0 g1:6:0 g3:4:0 b1:6:0 b2:4:0 r2:6:0 r3:6:0 d0:5:0" },
    { 0x02, 5, 1, 2, 11, { 5, 4, 4 }, "r0:10:0 g0:10:0 b0:10:0 r1:5:0 r0:1:10 g2:4:0 g1:4:0 g0:1:10 b3:1:0 g3:4:0 b1:4:0 b0:1:10 b3:1:1 b2:4:0 r2:5:0 b3:1:2 r3:5:0 b3:1:3 d0:5:0" },
    { 0x06, 5, 1, 2, 11, { 4, 5, 4 }, "r0:10:0 g0:10:0 b0:10:0 r1:4:0 r0:1:10 g3:1:4 g2:4:0 g1:5:0 g0:1:10 g3:4:0 b1:4:0 b0:1:10 b3:1:1 b2:4:0 r2:4:0 b3:1:0 b3:1:2 r3:4:0 g2:1:4 b3:1:3 d0:5:0" },
    { 0x0a, 5, 1, 2, 11, { 4, 4, 5 }, "r0:10:0 g0:10:0 b0:10:0 r1:4:0 r0:1:10 b2:1:4 g2:4:0 g1:4:0 g0:1:10 b3:1:0 g3:4:0 b1:5:0 b0:1:10 b2:4:0 r2:4:0 b3:1:1 b3:1:2 r3:4:0 b3:1:4 b3:1:3 d0:5:0" },
    { 0x0e, 5, 1, 2, 9, { 5, 5, 5 }, "r0:9:0 b2:1:4 g0:9:0 g2:1:4 b0:9:0 b3:1:4 r1:5:0 g3:1:4 g2:4:0 g1:5:0 b3:1:0 g3:4:0 b1:5:0 b3:1:1 b2:4:0 r2:5:0 b3:1:2 r3:5:0 b3:1:3 d0:5:0" },
    { 0x12, 5, 1, 2, 8, { 6, 5, 5 }, "r0:8:0 g3:1:4 b2:1:4 g0:8:0 b3:1:2 g2:1:4 b0:8:0 b3:1:3 b3:1:4 r1:6:0 g2:4:0 g1:5:0 b3:1:0 g3:4:0 b1:5:0 b3:1:1 b2:4:0 r2:6:0 r3:6:0 d0:5:0" },
    { 0x16, 5, 1, 2, 8, { 5, 6, 5 }, "r0:8:0 b3:1:0 b2:1:4 g0:8:0 g2:1:5 g2:1:4 b0:8:0 g3:1:5 b3:1:4 r1:5:0 g3:1:4 g2:4:0 g1:6:0 g3:4:0 b1:5:0 b3:1:1 b2:4:0 r2:5:0 b3:1:2 r3:5:0 b3:1:3 d0:5:0" },
    { 0x1a, 5, 1, 2, 8, { 5, 5, 6 }, "r0:8:0 b3:1:1 b2:1:4 g0:8:0 b2:1:5 g2:1:4 b0:8:0 b3:1:5 b3:1:4 r1:5:0 g3:1:4 g2:4:0 g1:5:0 b3:1:0 g3:4:0 b1:6:0 b2:4:0 r2:5:0 b3:1:2 r3:5:0 b3:1:3 d0:5:0" },
    { 0x1e, 5, 0, 2, 6, { 6, 6, 6 }, "r0:6:0 g3:1:4 b3:1:0 b3:1:1 b2:1:4 g0:6:0 g2:1:5 b2:1:5 b3:1:2 g2:1:4 b0:6:0 g3:1:5 b3:1:3 b3:1:5 b3:1:4 r1:6:0 g2:4:0 g1:6:0 g3:4:0 b1:6:0 b2:4:0 r2:6:0 r3:6:0 d0:5:0" },
    { 0x03, 5, 0, 1, 10, { 10, 10, 10 }, "r0:10:0 g0:10:0 b0:10:0 r1:10:0 g1:10:0 b1:10:0" },
    { 0x07, 5, 1, 1, 11, { 9, 9, 9 }, "r0:10:0 g0:10:0 b0:10:0 r1:9:0 r0:1:10 g1:9:0 g0:1:10 b1:9:0 b0:1:10" },
    { 0x0b, 5, 1, 1, 12, { 8, 8, 8 }, "r0:10:0 g0:10:0 b0:10:0 r1:8:0 r0:2:10r g1:8:0 g0:2:10r b1:8:0 b0:2:10r" },
    { 0x0f, 5, 1, 1, 16, { 4, 4, 4 }, "r0:10:0 g0:10:0 b0:10:0 r1:4:0 r0:6:10r g1:4:0 g0:6:10r b1:4:0 b0:6:10r" },
};

static int sign_extend(int v, int bits) {
    int sh = 32 - bits;
    return (int)((unsigned)v << sh) >> sh;
}

static int unquantize(int x, int bits, bool sgn) {
    if (!sgn) {
        if (bits >= 15) return x;
        if (x == 0) return 0;
        if (x == (1 << bits) - 1) return 0xFFFF;
        return ((x << 15) + 0x4000) >> (bits - 1);
    }
    if (bits >= 16) return x;
    bool neg = x < 0;
    if (neg) x = -x;
    int u;
    if (x == 0) u = 0;
    else if (x >= (1 << (bits - 1)) - 1) u = 0x7FFF;
    else u = ((x << 15) + 0x4000) >> (bits - 1);
    return neg ? -u : u;
}

static float finish_half(int x, bool sgn) {
    uint16_t h;
    if (!sgn) h = (uint16_t)((x * 31) >> 6);
    else {
        int v = x < 0 ? -(((-x) * 31) >> 5) : (x * 31) >> 5;
        h = v < 0 ? (uint16_t)(0x8000 | (-v)) : (uint16_t)v;
    }
    return imgr_half(h);
}

void bc6h_block(const uint8_t* b, float out[48], bool sgn) {
    int mode = -1;
    unsigned c2 = b[0] & 3, c5 = b[0] & 31;
    for (int i = 0; i < 14 && mode < 0; i++)
        if ((BC6_MODES[i].code_bits == 2 && c2 < 2 && BC6_MODES[i].code == c2) ||
            (BC6_MODES[i].code_bits == 5 && c2 >= 2 && BC6_MODES[i].code == c5))
            mode = i;
    if (mode < 0) { // reserved: black
        memset(out, 0, sizeof(float) * 48);
        return;
    }
    const Bc6Mode* m = &BC6_MODES[mode];
    Bits s = { b, m->code_bits };
    int e[3][4] = { { 0 } }, part = 0; // [channel][w x y z]
    for (const char* p = m->layout; *p;) {
        char ch = p[0];
        int ei = p[1] - '0', n = 0, sh = 0;
        p += 3;
        while (*p >= '0' && *p <= '9') n = n * 10 + (*p++ - '0');
        p++;
        while (*p >= '0' && *p <= '9') sh = sh * 10 + (*p++ - '0');
        bool rev = *p == 'r';
        if (rev) p++;
        while (*p == ' ') p++;
        unsigned v = 0;
        for (int k = 0; k < n; k++) v |= bits(&s, 1) << (sh + (rev ? n - 1 - k : k));
        if (ch == 'd') part = (int)v;
        else e[ch == 'r' ? 0 : ch == 'g' ? 1 : 2][ei] |= (int)v;
    }
    int ne = m->ns * 2;
    for (int c = 0; c < 3; c++) {
        if (sgn) e[c][0] = sign_extend(e[c][0], m->epb);
        for (int k = 1; k < ne; k++) {
            if (m->transformed) {
                int dlt = sign_extend(e[c][k], m->db[c]);
                e[c][k] = (e[c][0] + dlt) & ((1 << m->epb) - 1);
                if (sgn) e[c][k] = sign_extend(e[c][k], m->epb);
            } else if (sgn) {
                e[c][k] = sign_extend(e[c][k], m->epb);
            }
        }
        for (int k = 0; k < ne; k++) e[c][k] = unquantize(e[c][k], m->epb, sgn);
    }
    int ib = m->ns == 2 ? 3 : 4;
    const Part* pt = m->ns == 2 ? &P2[part] : NULL; // BC6H's 32 partitions: BC7's first ones
    s.at = m->ns == 2 ? 82 : 65;
    for (int i = 0; i < 16; i++) {
        bool anchor = i == 0 || (pt && (pt->anchors >> i & 1));
        int ix = (int)bits(&s, ib - (anchor ? 1 : 0));
        int sub = pt ? pt->s[i] - '0' : 0, w = weights(ib)[ix];
        for (int c = 0; c < 3; c++) {
            int v = ((64 - w) * e[c][sub * 2] + w * e[c][sub * 2 + 1] + 32) >> 6;
            out[i * 3 + c] = finish_half(v, sgn);
        }
    }
}

// ---------------------------------------------------------------------------
// The file
// ---------------------------------------------------------------------------

enum { F_NONE = 0, F_BC1, F_BC2, F_BC3, F_BC4U, F_BC4S, F_BC5U, F_BC5S, F_BC6U, F_BC6S, F_BC7, F_RGBA8, F_BGRA8, F_BGRX8,
       F_RGBA16, F_RGBA16F, F_RGBA32F, F_R16F, F_R32F, F_RG16F, F_RG32F, F_R8, F_RG8, F_R16, F_RGB10A2, F_MASKS };

static int dxgi_format(uint32_t f) {
    switch (f) {
    case 70: case 71: case 72: return F_BC1;
    case 73: case 74: case 75: return F_BC2;
    case 76: case 77: case 78: return F_BC3;
    case 79: case 80: return F_BC4U;
    case 81: return F_BC4S;
    case 82: case 83: return F_BC5U;
    case 84: return F_BC5S;
    case 94: case 95: return F_BC6U;
    case 96: return F_BC6S;
    case 97: case 98: case 99: return F_BC7;
    case 27: case 28: case 29: case 30: case 31: case 32: return F_RGBA8;
    case 87: case 90: case 91: return F_BGRA8;
    case 88: case 92: case 93: return F_BGRX8;
    case 10: return F_RGBA16F;
    case 11: case 12: return F_RGBA16;
    case 2: return F_RGBA32F;
    case 54: return F_R16F;
    case 41: return F_R32F;
    case 34: return F_RG16F;
    case 16: return F_RG32F;
    case 61: case 62: case 63: return F_R8;
    case 49: case 50: case 51: return F_RG8;
    case 56: case 57: return F_R16;
    case 24: case 25: return F_RGB10A2;
    default: return F_NONE;
    }
}

static int bits_shift(uint32_t m) {
    int s = 0;
    if (!m) return 0;
    while (!(m & 1)) m >>= 1, s++;
    return s;
}

static float mask_f(uint32_t v, uint32_t m) {
    if (!m) return 0.0f;
    int s = bits_shift(m);
    return (float)((v & m) >> s) / (float)(m >> s);
}

bool image_decode_dds(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 128 || memcmp(d, "DDS ", 4) != 0 || le32(d + 4) != 124) goto bad;
    int h = (int)le32(d + 12), w = (int)le32(d + 16);
    uint32_t pf_flags = le32(d + 80), fourcc = le32(d + 84), bitcount = le32(d + 88);
    uint32_t mr = le32(d + 92), mg = le32(d + 96), mb = le32(d + 100), ma = le32(d + 104);
    size_t off = 128;
    int fmt = F_NONE;
    bool premul = false;
    if (pf_flags & 4) { // fourCC
        char cc[5] = { (char)d[84], (char)d[85], (char)d[86], (char)d[87], 0 };
        if (!strcmp(cc, "DX10")) {
            if (n < 148) goto bad;
            fmt = dxgi_format(le32(d + 128));
            off = 148;
        } else if (!strcmp(cc, "DXT1")) fmt = F_BC1;
        else if (!strcmp(cc, "DXT2") || !strcmp(cc, "DXT3")) fmt = F_BC2, premul = cc[3] == '2';
        else if (!strcmp(cc, "DXT4") || !strcmp(cc, "DXT5")) fmt = F_BC3, premul = cc[3] == '4';
        else if (!strcmp(cc, "ATI1") || !strcmp(cc, "BC4U")) fmt = F_BC4U;
        else if (!strcmp(cc, "BC4S")) fmt = F_BC4S;
        else if (!strcmp(cc, "ATI2") || !strcmp(cc, "BC5U")) fmt = F_BC5U;
        else if (!strcmp(cc, "BC5S")) fmt = F_BC5S;
        else if (fourcc == 36) fmt = F_RGBA16;
        else if (fourcc == 113) fmt = F_RGBA16F;
        else if (fourcc == 116) fmt = F_RGBA32F;
        else if (fourcc == 111) fmt = F_R16F;
        else if (fourcc == 114) fmt = F_R32F;
        else if (fourcc == 112) fmt = F_RG16F;
        else if (fourcc == 115) fmt = F_RG32F;
    } else if (pf_flags & (0x40 | 0x20000 | 0x2 | 0x1)) { // RGB, luminance, alpha by their masks
        fmt = F_MASKS;
    }
    if (fmt == F_NONE) {
        imgr_err(err, cap, N_("Formato de DDS não suportado."));
        return false;
    }
    bool is_float = fmt == F_BC6U || fmt == F_BC6S || fmt == F_RGBA16F || fmt == F_RGBA32F || fmt == F_R16F ||
                    fmt == F_R32F || fmt == F_RG16F || fmt == F_RG32F;
    if (is_float ? !imgr_allocf(out, w, h, err, cap) : !imgr_alloc8(out, w, h, err, cap)) return false;
    const uint8_t* p = d + off;
    size_t avail = n - off;
    bool block = fmt <= F_BC7;
    if (block) {
        int bw = (w + 3) / 4, bh = (h + 3) / 4;
        size_t bsz = fmt == F_BC1 || fmt == F_BC4U || fmt == F_BC4S ? 8 : 16;
        if ((size_t)bw * bh * bsz > avail) goto bad_free;
        for (int by = 0; by < bh; by++)
            for (int bx = 0; bx < bw; bx++) {
                const uint8_t* blk = p + ((size_t)by * bw + bx) * bsz;
                uint8_t px[64];
                float pf[48];
                switch (fmt) {
                case F_BC1: bc1_block(blk, px, true); break;
                case F_BC2: bc2_block(blk, px); break;
                case F_BC3: bc3_block(blk, px); break;
                case F_BC4U: case F_BC4S: {
                    uint8_t g[16];
                    bc4_block(blk, g, fmt == F_BC4S);
                    for (int i = 0; i < 16; i++) px[i * 4] = px[i * 4 + 1] = px[i * 4 + 2] = g[i], px[i * 4 + 3] = 255;
                } break;
                case F_BC5U: case F_BC5S: {
                    uint8_t r[16], g[16];
                    bc4_block(blk, r, fmt == F_BC5S);
                    bc4_block(blk + 8, g, fmt == F_BC5S);
                    for (int i = 0; i < 16; i++) { // a normal map's two channels: blue rebuilt (unit length)
                        float x = r[i] / 127.5f - 1.0f, y = g[i] / 127.5f - 1.0f, z2 = 1.0f - x * x - y * y;
                        px[i * 4] = r[i], px[i * 4 + 1] = g[i];
                        px[i * 4 + 2] = (uint8_t)((sqrtf(z2 > 0.0f ? z2 : 0.0f) * 0.5f + 0.5f) * 255.0f + 0.5f);
                        px[i * 4 + 3] = 255;
                    }
                } break;
                case F_BC6U: case F_BC6S: bc6h_block(blk, pf, fmt == F_BC6S); break;
                default: bc7_block(blk, px); break;
                }
                for (int y = 0; y < 4; y++)
                    for (int x = 0; x < 4; x++) {
                        int ox = bx * 4 + x, oy = by * 4 + y, i = y * 4 + x;
                        if (ox >= w || oy >= h) continue;
                        size_t o = (size_t)oy * w + ox;
                        if (is_float) {
                            float* q = out->rgbaf + o * 4;
                            q[0] = pf[i * 3], q[1] = pf[i * 3 + 1], q[2] = pf[i * 3 + 2], q[3] = 1.0f;
                        } else {
                            uint8_t* q = out->rgba8 + o * 4;
                            memcpy(q, px + i * 4, 4);
                            if (premul && q[3] > 0 && q[3] < 255) // DXT2 / DXT4: back to straight color
                                for (int k = 0; k < 3; k++) {
                                    unsigned c = (q[k] * 255u + q[3] / 2) / q[3];
                                    q[k] = (uint8_t)(c > 255 ? 255 : c);
                                }
                        }
                    }
            }
        return true;
    }
    int bpp = fmt == F_MASKS ? (int)(bitcount + 7) / 8
            : fmt == F_RGBA32F ? 16 : fmt == F_RGBA16F || fmt == F_RGBA16 || fmt == F_RG32F ? 8
            : fmt == F_R8 ? 1 : fmt == F_RG8 || fmt == F_R16F || fmt == F_R16 ? 2 : 4;
    if (bpp < 1 || bpp > 16 || (size_t)w * h * bpp > avail) goto bad_free;
    for (size_t i = 0; i < (size_t)w * h; i++) {
        const uint8_t* s = p + i * bpp;
        float c[4] = { 0, 0, 0, 1 };
        switch (fmt) {
        case F_RGBA8: for (int k = 0; k < 4; k++) c[k] = s[k] / 255.0f; break;
        case F_BGRA8: c[0] = s[2] / 255.0f, c[1] = s[1] / 255.0f, c[2] = s[0] / 255.0f, c[3] = s[3] / 255.0f; break;
        case F_BGRX8: c[0] = s[2] / 255.0f, c[1] = s[1] / 255.0f, c[2] = s[0] / 255.0f; break;
        case F_RGBA16: for (int k = 0; k < 4; k++) c[k] = le16(s + 2 * k) / 65535.0f; break;
        case F_RGBA16F: for (int k = 0; k < 4; k++) c[k] = imgr_half(le16(s + 2 * k)); break;
        case F_RGBA32F: for (int k = 0; k < 4; k++) { uint32_t u = le32(s + 4 * k); memcpy(&c[k], &u, 4); } break;
        case F_R16F: c[0] = c[1] = c[2] = imgr_half(le16(s)); break;
        case F_R32F: { uint32_t u = le32(s); memcpy(&c[0], &u, 4); c[1] = c[2] = c[0]; } break;
        case F_RG16F: c[0] = imgr_half(le16(s)), c[1] = imgr_half(le16(s + 2)), c[2] = 0.0f; break;
        case F_RG32F: { uint32_t u = le32(s), v = le32(s + 4); memcpy(&c[0], &u, 4); memcpy(&c[1], &v, 4); c[2] = 0.0f; } break;
        case F_R8: c[0] = c[1] = c[2] = s[0] / 255.0f; break;
        case F_RG8: c[0] = s[0] / 255.0f, c[1] = s[1] / 255.0f, c[2] = 0.0f; break;
        case F_R16: c[0] = c[1] = c[2] = le16(s) / 65535.0f; break;
        case F_RGB10A2: {
            uint32_t v = le32(s);
            c[0] = (v & 1023) / 1023.0f, c[1] = (v >> 10 & 1023) / 1023.0f, c[2] = (v >> 20 & 1023) / 1023.0f, c[3] = (v >> 30) / 3.0f;
        } break;
        default: { // masks
            uint32_t v = 0;
            for (int k = 0; k < bpp && k < 4; k++) v |= (uint32_t)s[k] << (8 * k);
            if (pf_flags & 0x20000) c[0] = c[1] = c[2] = mask_f(v, mr);
            else if ((pf_flags & 0x2) && !(pf_flags & 0x40)) c[0] = c[1] = c[2] = 1.0f;
            else c[0] = mask_f(v, mr), c[1] = mask_f(v, mg), c[2] = mask_f(v, mb);
            if ((pf_flags & 0x3) && ma) c[3] = mask_f(v, ma);
        }
        }
        if (is_float) {
            memcpy(out->rgbaf + i * 4, c, sizeof c);
        } else {
            for (int k = 0; k < 4; k++) out->rgba8[i * 4 + k] = (uint8_t)(fminf(fmaxf(c[k], 0.0f), 1.0f) * 255.0f + 0.5f);
        }
    }
    return true;
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo DDS danificado."));
    return false;
}

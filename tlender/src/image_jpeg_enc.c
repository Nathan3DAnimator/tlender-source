// Baseline JPEG encoder (JFIF): the quantization and Huffman tables of the standard's Annex K, quality scaled like
// libjpeg's jpeg_set_quality, YCbCr with 2x2 chroma subsampling (libjpeg's default, what Blender writes) or grey.
#include "imageout.h"
#include <math.h>
#include <stdlib.h>
#include <string.h>

static const uint8_t ZIGZAG[64] = { 0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,
                                    12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13, 6,  7,  14, 21, 28,
                                    35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51,
                                    58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };
static const uint8_t STD_LUM_Q[64] = { 16, 11, 10, 16, 24,  40,  51,  61,  12, 12, 14, 19, 26,  58,  60,  55,
                                       14, 13, 16, 24, 40,  57,  69,  56,  14, 17, 22, 29, 51,  87,  80,  62,
                                       18, 22, 37, 56, 68,  109, 103, 77,  24, 35, 55, 64, 81,  104, 113, 92,
                                       49, 64, 78, 87, 103, 121, 120, 101, 72, 92, 95, 98, 112, 100, 103, 99 };
static const uint8_t STD_CHR_Q[64] = { 17, 18, 24, 47, 99, 99, 99, 99, 18, 21, 26, 66, 99, 99, 99, 99,
                                       24, 26, 56, 99, 99, 99, 99, 99, 47, 66, 99, 99, 99, 99, 99, 99,
                                       99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99,
                                       99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99, 99 };
// Annex K.3 Huffman tables: counts of codes per length (1..16) and the symbols
static const uint8_t DC_LUM_BITS[16] = { 0, 1, 5, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0, 0, 0 };
static const uint8_t DC_LUM_VAL[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const uint8_t DC_CHR_BITS[16] = { 0, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 0, 0, 0 };
static const uint8_t DC_CHR_VAL[12] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 };
static const uint8_t AC_LUM_BITS[16] = { 0, 2, 1, 3, 3, 2, 4, 3, 5, 5, 4, 4, 0, 0, 1, 0x7d };
static const uint8_t AC_LUM_VAL[162] = {
    0x01, 0x02, 0x03, 0x00, 0x04, 0x11, 0x05, 0x12, 0x21, 0x31, 0x41, 0x06, 0x13, 0x51, 0x61, 0x07, 0x22, 0x71, 0x14,
    0x32, 0x81, 0x91, 0xa1, 0x08, 0x23, 0x42, 0xb1, 0xc1, 0x15, 0x52, 0xd1, 0xf0, 0x24, 0x33, 0x62, 0x72, 0x82, 0x09,
    0x0a, 0x16, 0x17, 0x18, 0x19, 0x1a, 0x25, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x34, 0x35, 0x36, 0x37, 0x38, 0x39, 0x3a,
    0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64, 0x65,
    0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x83, 0x84, 0x85, 0x86, 0x87, 0x88,
    0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7, 0xa8, 0xa9,
    0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8, 0xc9, 0xca,
    0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe1, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9, 0xea,
    0xf1, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa };
static const uint8_t AC_CHR_BITS[16] = { 0, 2, 1, 2, 4, 4, 3, 4, 7, 5, 4, 4, 0, 1, 2, 0x77 };
static const uint8_t AC_CHR_VAL[162] = {
    0x00, 0x01, 0x02, 0x03, 0x11, 0x04, 0x05, 0x21, 0x31, 0x06, 0x12, 0x41, 0x51, 0x07, 0x61, 0x71, 0x13, 0x22, 0x32,
    0x81, 0x08, 0x14, 0x42, 0x91, 0xa1, 0xb1, 0xc1, 0x09, 0x23, 0x33, 0x52, 0xf0, 0x15, 0x62, 0x72, 0xd1, 0x0a, 0x16,
    0x24, 0x34, 0xe1, 0x25, 0xf1, 0x17, 0x18, 0x19, 0x1a, 0x26, 0x27, 0x28, 0x29, 0x2a, 0x35, 0x36, 0x37, 0x38, 0x39,
    0x3a, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x63, 0x64,
    0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x73, 0x74, 0x75, 0x76, 0x77, 0x78, 0x79, 0x7a, 0x82, 0x83, 0x84, 0x85, 0x86,
    0x87, 0x88, 0x89, 0x8a, 0x92, 0x93, 0x94, 0x95, 0x96, 0x97, 0x98, 0x99, 0x9a, 0xa2, 0xa3, 0xa4, 0xa5, 0xa6, 0xa7,
    0xa8, 0xa9, 0xaa, 0xb2, 0xb3, 0xb4, 0xb5, 0xb6, 0xb7, 0xb8, 0xb9, 0xba, 0xc2, 0xc3, 0xc4, 0xc5, 0xc6, 0xc7, 0xc8,
    0xc9, 0xca, 0xd2, 0xd3, 0xd4, 0xd5, 0xd6, 0xd7, 0xd8, 0xd9, 0xda, 0xe2, 0xe3, 0xe4, 0xe5, 0xe6, 0xe7, 0xe8, 0xe9,
    0xea, 0xf2, 0xf3, 0xf4, 0xf5, 0xf6, 0xf7, 0xf8, 0xf9, 0xfa };

typedef struct HuffEnc {
    uint16_t code[256];
    uint8_t len[256];
} HuffEnc;

static void huff_make(HuffEnc* h, const uint8_t bits[16], const uint8_t* vals) {
    int code = 0, k = 0;
    memset(h, 0, sizeof *h);
    for (int l = 1; l <= 16; l++) {
        for (int i = 0; i < bits[l - 1]; i++, k++) {
            h->code[vals[k]] = (uint16_t)code++;
            h->len[vals[k]] = (uint8_t)l;
        }
        code <<= 1;
    }
}

typedef struct JBuf {
    uint8_t* p;
    size_t n, cap;
    bool fail;
    uint32_t bitbuf;
    int bitcnt;
} JBuf;

static void jb_put(JBuf* b, const void* d, size_t n) {
    if (b->fail) return;
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 65536;
        while (cap < b->n + n) cap *= 2;
        uint8_t* np = realloc(b->p, cap);
        if (!np) {
            b->fail = true;
            return;
        }
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
static void jb_u8(JBuf* b, int v) {
    uint8_t c = (uint8_t)v;
    jb_put(b, &c, 1);
}
static void jb_u16(JBuf* b, int v) {
    jb_u8(b, v >> 8);
    jb_u8(b, v & 255);
}

static void put_bits(JBuf* b, uint32_t code, int len) {
    b->bitbuf = (b->bitbuf << len) | (code & ((1u << len) - 1));
    b->bitcnt += len;
    while (b->bitcnt >= 8) {
        int c = (int)((b->bitbuf >> (b->bitcnt - 8)) & 255);
        jb_u8(b, c);
        if (c == 0xFF) jb_u8(b, 0); // byte stuffing
        b->bitcnt -= 8;
    }
}

static void flush_bits(JBuf* b) {
    if (b->bitcnt > 0) put_bits(b, 0x7F, 8 - b->bitcnt); // pad with ones
}

static float g_cos[8][8];
static bool g_cos_ready;

// Forward DCT of an 8x8 block (separable, float) and quantization into zigzag order
static void fdct_quant(const float in[64], const float qdiv[64], int out[64]) {
    float tmp[64], res[64];
    for (int y = 0; y < 8; y++)
        for (int u = 0; u < 8; u++) {
            float s = 0;
            for (int x = 0; x < 8; x++) s += in[y * 8 + x] * g_cos[u][x];
            tmp[y * 8 + u] = s;
        }
    for (int u = 0; u < 8; u++)
        for (int v = 0; v < 8; v++) {
            float s = 0;
            for (int y = 0; y < 8; y++) s += tmp[y * 8 + u] * g_cos[v][y];
            res[v * 8 + u] = s;
        }
    for (int i = 0; i < 64; i++) {
        float q = res[ZIGZAG[i]] / qdiv[ZIGZAG[i]];
        out[i] = (int)(q < 0 ? q - 0.5f : q + 0.5f);
    }
}

static void encode_block(JBuf* b, const int blk[64], int* dc_prev, const HuffEnc* dc, const HuffEnc* ac) {
    int diff = blk[0] - *dc_prev;
    *dc_prev = blk[0];
    int a = diff < 0 ? -diff : diff, nb = 0;
    while (a) {
        nb++;
        a >>= 1;
    }
    put_bits(b, dc->code[nb], dc->len[nb]);
    if (nb) put_bits(b, (uint32_t)(diff < 0 ? diff - 1 : diff), nb);
    int run = 0;
    for (int i = 1; i < 64; i++) {
        int v = blk[i];
        if (v == 0) {
            run++;
            continue;
        }
        while (run > 15) {
            put_bits(b, ac->code[0xF0], ac->len[0xF0]);
            run -= 16;
        }
        a = v < 0 ? -v : v;
        nb = 0;
        while (a) {
            nb++;
            a >>= 1;
        }
        int sym = (run << 4) | nb;
        put_bits(b, ac->code[sym], ac->len[sym]);
        put_bits(b, (uint32_t)(v < 0 ? v - 1 : v), nb);
        run = 0;
    }
    if (run) put_bits(b, ac->code[0], ac->len[0]); // EOB
}

static void write_dht(JBuf* b, int cls_id, const uint8_t bits[16], const uint8_t* vals) {
    int n = 0;
    for (int i = 0; i < 16; i++) n += bits[i];
    jb_u16(b, 0xFFC4);
    jb_u16(b, 2 + 1 + 16 + n);
    jb_u8(b, cls_id);
    jb_put(b, bits, 16);
    jb_put(b, vals, (size_t)n);
}

uint8_t* jpeg_encode(const uint8_t* pix, int w, int h, int comps, int quality, size_t* out_len) {
    if (w <= 0 || h <= 0 || w > 65535 || h > 65535) return NULL;
    if (!g_cos_ready) {
        for (int u = 0; u < 8; u++)
            for (int x = 0; x < 8; x++)
                g_cos[u][x] = (float)((u == 0 ? sqrt(0.125) : 0.5) * cos((2 * x + 1) * u * 3.14159265358979 / 16.0));
        g_cos_ready = true;
    }
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    int scale = quality < 50 ? 5000 / quality : 200 - quality * 2; // libjpeg's jpeg_quality_scaling
    uint8_t qt[2][64];
    float qdiv[2][64];
    for (int i = 0; i < 64; i++) {
        int l = (STD_LUM_Q[i] * scale + 50) / 100, c = (STD_CHR_Q[i] * scale + 50) / 100;
        qt[0][i] = (uint8_t)(l < 1 ? 1 : l > 255 ? 255 : l);
        qt[1][i] = (uint8_t)(c < 1 ? 1 : c > 255 ? 255 : c);
        qdiv[0][i] = qt[0][i];
        qdiv[1][i] = qt[1][i];
    }
    bool color = comps >= 3;
    HuffEnc dcl, acl, dcc, acc;
    huff_make(&dcl, DC_LUM_BITS, DC_LUM_VAL);
    huff_make(&acl, AC_LUM_BITS, AC_LUM_VAL);
    huff_make(&dcc, DC_CHR_BITS, DC_CHR_VAL);
    huff_make(&acc, AC_CHR_BITS, AC_CHR_VAL);
    JBuf b = { 0 };
    static const uint8_t app0[16] = { 0xFF, 0xD8, 0xFF, 0xE0, 0, 16, 'J', 'F', 'I', 'F', 0, 1, 1, 0, 0, 1 };
    jb_put(&b, app0, 16);
    jb_u16(&b, 1);
    jb_u16(&b, 0);
    for (int t = 0; t < (color ? 2 : 1); t++) { // DQT in zigzag order
        jb_u16(&b, 0xFFDB);
        jb_u16(&b, 67);
        jb_u8(&b, t);
        for (int i = 0; i < 64; i++) jb_u8(&b, qt[t][ZIGZAG[i]]);
    }
    jb_u16(&b, 0xFFC0); // SOF0
    jb_u16(&b, 8 + 3 * (color ? 3 : 1));
    jb_u8(&b, 8);
    jb_u16(&b, h);
    jb_u16(&b, w);
    jb_u8(&b, color ? 3 : 1);
    if (color) {
        static const uint8_t comp[9] = { 1, 0x22, 0, 2, 0x11, 1, 3, 0x11, 1 };
        jb_put(&b, comp, 9);
    } else {
        static const uint8_t comp[3] = { 1, 0x11, 0 };
        jb_put(&b, comp, 3);
    }
    write_dht(&b, 0x00, DC_LUM_BITS, DC_LUM_VAL);
    write_dht(&b, 0x10, AC_LUM_BITS, AC_LUM_VAL);
    if (color) {
        write_dht(&b, 0x01, DC_CHR_BITS, DC_CHR_VAL);
        write_dht(&b, 0x11, AC_CHR_BITS, AC_CHR_VAL);
    }
    jb_u16(&b, 0xFFDA); // SOS
    if (color) {
        static const uint8_t sos[12] = { 0, 12, 3, 1, 0x00, 2, 0x11, 3, 0x11, 0, 63, 0 };
        jb_put(&b, sos, 12);
    } else {
        static const uint8_t sos[8] = { 0, 8, 1, 1, 0x00, 0, 63, 0 };
        jb_put(&b, sos, 8);
    }
    int dc[3] = { 0, 0, 0 };
    float blk[64];
    int q[64];
    int mcu = color ? 16 : 8;
    for (int my = 0; my < h; my += mcu)
        for (int mx = 0; mx < w; mx += mcu) {
            if (!color) {
                for (int y = 0; y < 8; y++)
                    for (int x = 0; x < 8; x++) {
                        int sx = mx + x < w ? mx + x : w - 1, sy = my + y < h ? my + y : h - 1;
                        blk[y * 8 + x] = (float)pix[((size_t)sy * w + sx) * comps] - 128.0f;
                    }
                fdct_quant(blk, qdiv[0], q);
                encode_block(&b, q, &dc[0], &dcl, &acl);
                continue;
            }
            float Y[256], Cb[64], Cr[64];
            memset(Cb, 0, sizeof Cb);
            memset(Cr, 0, sizeof Cr);
            for (int y = 0; y < 16; y++)
                for (int x = 0; x < 16; x++) { // edge pixels repeat (libjpeg's edge expansion)
                    int sx = mx + x < w ? mx + x : w - 1, sy = my + y < h ? my + y : h - 1;
                    const uint8_t* p = pix + ((size_t)sy * w + sx) * comps;
                    float r = p[0], g = p[1], bl = p[2];
                    Y[y * 16 + x] = 0.299f * r + 0.587f * g + 0.114f * bl - 128.0f;
                    Cb[(y >> 1) * 8 + (x >> 1)] += 0.25f * (-0.168735892f * r - 0.331264108f * g + 0.5f * bl);
                    Cr[(y >> 1) * 8 + (x >> 1)] += 0.25f * (0.5f * r - 0.418687589f * g - 0.081312411f * bl);
                }
            for (int by = 0; by < 2; by++)
                for (int bx = 0; bx < 2; bx++) {
                    for (int y = 0; y < 8; y++)
                        for (int x = 0; x < 8; x++) blk[y * 8 + x] = Y[(by * 8 + y) * 16 + bx * 8 + x];
                    fdct_quant(blk, qdiv[0], q);
                    encode_block(&b, q, &dc[0], &dcl, &acl);
                }
            fdct_quant(Cb, qdiv[1], q);
            encode_block(&b, q, &dc[1], &dcc, &acc);
            fdct_quant(Cr, qdiv[1], q);
            encode_block(&b, q, &dc[2], &dcc, &acc);
        }
    flush_bits(&b);
    jb_u16(&b, 0xFFD9);
    if (b.fail) {
        free(b.p);
        return NULL;
    }
    *out_len = b.n;
    return b.p;
}

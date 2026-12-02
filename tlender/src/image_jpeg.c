// JPEG reader (image.h): baseline and extended sequential (SOF0/SOF1) and progressive (SOF2) Huffman files, 8-bit,
// grayscale, YCbCr, RGB (Adobe transform 0) and CMYK/YCCK, any sampling factors, restart intervals. The steps are the
// ones libjpeg(-turbo) uses by default, so the pixels match what Blender and most programs show: the "islow" integer
// IDCT (jidctint.c), fancy (triangle) upsampling of h2v1/h1v2/h2v2 chroma (jdsample.c) and the fixed-point YCbCr
// tables (jdcolor.c). Arithmetic coding, 12-bit and lossless files are refused with a message.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"

#define JPEG_MAX_COMPS 4

// YCbCr to RGB, built once (image_cache_prefetch builds them before decoding on several threads)
static int g_cr_r[256], g_cb_b[256], g_cr_g[256], g_cb_g[256];
static bool g_tables;
void jpeg_tables_init(void) {
    if (g_tables) return;
    for (int i = 0; i < 256; i++) {
        int x = i - 128;
        g_cr_r[i] = (91881 * x + 32768) >> 16;   // FIX(1.40200)
        g_cb_b[i] = (116130 * x + 32768) >> 16;  // FIX(1.77200)
        g_cr_g[i] = -46802 * x;                   // FIX(0.71414)
        g_cb_g[i] = -22554 * x + 32768;           // FIX(0.34414), + ONE_HALF
    }
    g_tables = true;
}

static const uint8_t ZIGZAG[64 + 16] = { // natural order index of the k-th zigzag coefficient (+16 for corrupt runs)
    0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48, 41, 34, 27, 20, 13,
    6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23, 30, 37, 44, 51, 58, 59, 52, 45, 38, 31,
    39, 46, 53, 60, 61, 54, 47, 55, 62, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63, 63
};

typedef struct Huff {
    uint16_t fast[512];   // 9-bit lookup: (length << 8) | value, 0 = longer code
    int32_t maxcode[18];  // largest code of each length (-1 none), [17] sentinel
    int32_t valptr[17];
    int32_t mincode[17];
    uint8_t vals[256];
    bool defined;
} Huff;

typedef struct Comp {
    int id, h, v, tq;
    int bw, bh;           // blocks per row / column in the padded MCU grid
    int cw, ch;           // samples of the component (downsampled size)
    int16_t* coef;        // bw * bh blocks of 64 coefficients, natural order, not dequantized
    int dc_pred;
    int td, ta;           // Huffman tables of the current scan
} Comp;

typedef struct Jpeg {
    const uint8_t* data;
    size_t len, pos;
    int width, height, ncomp;
    bool progressive;
    Comp comp[JPEG_MAX_COMPS];
    int hmax, vmax, mcux, mcuy;
    uint16_t qt[4][64];   // natural order
    bool qt_defined[4];
    Huff dc[4], ac[4];
    int restart_interval;
    int adobe_transform;  // -1: no Adobe marker
    bool jfif;
    // Bit reader of the current scan
    const uint8_t* bp;
    const uint8_t* bend;
    uint64_t acc;
    int bits;
    bool marker_hit;
    int eobrun;
    char* err;
    size_t err_cap;
} Jpeg;

// Errors are msgids (shown with TR, like the PNG reader's).
#define CORRUPT N_("JPEG corrompido ou incompleto.")
#define UNSUPPORTED N_("JPEG com formato não suportado (só 8 bits, sequencial ou progressivo, sem codificação aritmética).")

static bool jfail(Jpeg* j, const char* msg) {
    if (j->err && j->err_cap) snprintf(j->err, j->err_cap, "%s", msg);
    return false;
}

// --- Bits ------------------------------------------------------------------------------------

static void bits_fill(Jpeg* j) {
    while (j->bits <= 56) {
        uint32_t b = 0;
        if (!j->marker_hit && j->bp < j->bend) {
            b = *j->bp;
            if (b == 0xFF) {
                uint8_t nx = j->bp + 1 < j->bend ? j->bp[1] : 0xD9;
                if (nx == 0x00) j->bp += 2;
                else if (nx == 0xFF) { // fill bytes before a marker
                    j->bp++;
                    continue;
                } else {
                    j->marker_hit = true; // a marker: zeros from here (the caller finds it)
                    b = 0;
                }
            } else {
                j->bp++;
            }
        }
        j->acc |= (uint64_t)b << (56 - j->bits);
        j->bits += 8;
    }
}

static inline uint32_t bits_get(Jpeg* j, int n) {
    if (n == 0) return 0;
    if (j->bits < n) bits_fill(j);
    uint32_t v = (uint32_t)(j->acc >> (64 - n));
    j->acc <<= n;
    j->bits -= n;
    return v;
}

static inline int bit1(Jpeg* j) { return (int)bits_get(j, 1); }

static inline int extend(uint32_t v, int s) { return s == 0 ? 0 : (v < (1u << (s - 1)) ? (int)v - (1 << s) + 1 : (int)v); }

static int huff_decode(Jpeg* j, const Huff* h) {
    if (j->bits < 16) bits_fill(j);
    uint32_t peek = (uint32_t)(j->acc >> (64 - 9));
    uint16_t f = h->fast[peek];
    if (f) {
        int l = f >> 8;
        j->acc <<= l;
        j->bits -= l;
        return f & 0xFF;
    }
    uint32_t code16 = (uint32_t)(j->acc >> (64 - 16));
    for (int l = 10; l <= 16; l++) {
        int32_t code = (int32_t)(code16 >> (16 - l));
        if (code <= h->maxcode[l]) {
            j->acc <<= l;
            j->bits -= l;
            int idx = h->valptr[l] + code - h->mincode[l];
            return idx >= 0 && idx < 256 ? h->vals[idx] : 0;
        }
    }
    j->acc <<= 16; // bad code: skip it
    j->bits -= 16;
    return 0;
}

static bool huff_build(Huff* h, const uint8_t counts[16], const uint8_t* vals, int nvals) {
    memset(h, 0, sizeof *h);
    memcpy(h->vals, vals, (size_t)nvals);
    int code = 0, k = 0;
    for (int l = 1; l <= 16; l++) {
        h->valptr[l] = k;
        h->mincode[l] = code;
        code += counts[l - 1];
        k += counts[l - 1];
        h->maxcode[l] = counts[l - 1] ? code - 1 : -1;
        if (code > (1 << l)) return false;
        if (l <= 9)
            for (int c = h->mincode[l]; c < code; c++) {
                int shift = 9 - l;
                for (int f = 0; f < (1 << shift); f++) h->fast[(c << shift) | f] = (uint16_t)(l << 8 | h->vals[h->valptr[l] + c - h->mincode[l]]);
            }
        code <<= 1;
    }
    h->maxcode[17] = 0x7FFFFFFF;
    h->defined = true;
    return true;
}

// --- Markers ---------------------------------------------------------------------------------

static int u16at(const Jpeg* j, size_t p) { return p + 1 < j->len ? (j->data[p] << 8) | j->data[p + 1] : 0; }

static bool read_dqt(Jpeg* j, size_t p, size_t end) {
    while (p < end) {
        int pq = j->data[p] >> 4, tq = j->data[p] & 15;
        p++;
        if (tq > 3) return jfail(j, CORRUPT);
        size_t need = pq ? 128 : 64;
        if (p + need > end) return jfail(j, CORRUPT);
        for (int k = 0; k < 64; k++) j->qt[tq][ZIGZAG[k]] = (uint16_t)(pq ? u16at(j, p + 2 * (size_t)k) : j->data[p + (size_t)k]);
        j->qt_defined[tq] = true;
        p += need;
    }
    return true;
}

static bool read_dht(Jpeg* j, size_t p, size_t end) {
    while (p < end) {
        if (p + 17 > end) return jfail(j, CORRUPT);
        int tc = j->data[p] >> 4, th = j->data[p] & 15;
        uint8_t counts[16];
        memcpy(counts, j->data + p + 1, 16);
        int n = 0;
        for (int i = 0; i < 16; i++) n += counts[i];
        p += 17;
        if (tc > 1 || th > 3 || n > 256 || p + (size_t)n > end) return jfail(j, CORRUPT);
        if (!huff_build(tc ? &j->ac[th] : &j->dc[th], counts, j->data + p, n)) return jfail(j, CORRUPT);
        p += (size_t)n;
    }
    return true;
}

static bool read_sof(Jpeg* j, size_t p, size_t end) {
    if (p + 6 > end) return jfail(j, CORRUPT);
    if (j->data[p] != 8) return jfail(j, UNSUPPORTED);
    j->height = u16at(j, p + 1);
    j->width = u16at(j, p + 3);
    j->ncomp = j->data[p + 5];
    if (j->width <= 0 || j->height <= 0) return jfail(j, CORRUPT);
    if (j->ncomp != 1 && j->ncomp != 3 && j->ncomp != 4) return jfail(j, UNSUPPORTED);
    if (p + 6 + 3 * (size_t)j->ncomp > end) return jfail(j, CORRUPT);
    if ((uint64_t)j->width * (uint64_t)j->height > (1ull << 28)) return jfail(j, N_("JPEG grande demais."));
    j->hmax = j->vmax = 1;
    for (int i = 0; i < j->ncomp; i++) {
        Comp* c = &j->comp[i];
        const uint8_t* q = j->data + p + 6 + 3 * i;
        c->id = q[0];
        c->h = q[1] >> 4;
        c->v = q[1] & 15;
        c->tq = q[2] & 3;
        if (c->h < 1 || c->h > 4 || c->v < 1 || c->v > 4) return jfail(j, CORRUPT);
        if (c->h > j->hmax) j->hmax = c->h;
        if (c->v > j->vmax) j->vmax = c->v;
    }
    j->mcux = (j->width + 8 * j->hmax - 1) / (8 * j->hmax);
    j->mcuy = (j->height + 8 * j->vmax - 1) / (8 * j->vmax);
    for (int i = 0; i < j->ncomp; i++) {
        Comp* c = &j->comp[i];
        c->bw = j->mcux * c->h;
        c->bh = j->mcuy * c->v;
        c->cw = (j->width * c->h + j->hmax - 1) / j->hmax;
        c->ch = (j->height * c->v + j->vmax - 1) / j->vmax;
        c->coef = calloc((size_t)c->bw * (size_t)c->bh * 64, sizeof(int16_t));
        if (!c->coef) return jfail(j, N_("Memória insuficiente para a imagem."));
    }
    return true;
}

// --- Scans -----------------------------------------------------------------------------------

static void decode_block_baseline(Jpeg* j, Comp* c, int16_t* blk) {
    int t = huff_decode(j, &j->dc[c->td]);
    int diff = t ? extend(bits_get(j, t > 16 ? 16 : t), t > 16 ? 16 : t) : 0;
    c->dc_pred += diff;
    blk[0] = (int16_t)c->dc_pred;
    const Huff* ac = &j->ac[c->ta];
    for (int k = 1; k < 64;) {
        int rs = huff_decode(j, ac);
        int r = rs >> 4, s = rs & 15;
        if (s) {
            k += r;
            if (k > 63) break;
            blk[ZIGZAG[k]] = (int16_t)extend(bits_get(j, s), s);
            k++;
        } else {
            if (r != 15) break;
            k += 16;
        }
    }
}

static void decode_dc_first(Jpeg* j, Comp* c, int16_t* blk, int al) {
    int t = huff_decode(j, &j->dc[c->td]);
    int diff = t ? extend(bits_get(j, t > 16 ? 16 : t), t > 16 ? 16 : t) : 0;
    c->dc_pred += diff;
    blk[0] = (int16_t)(c->dc_pred * (1 << al));
}

static void decode_dc_refine(Jpeg* j, int16_t* blk, int al) {
    if (bit1(j)) blk[0] = (int16_t)(blk[0] | (1 << al));
}

static void decode_ac_first(Jpeg* j, Comp* c, int16_t* blk, int ss, int se, int al) {
    if (j->eobrun > 0) {
        j->eobrun--;
        return;
    }
    const Huff* ac = &j->ac[c->ta];
    for (int k = ss; k <= se; k++) {
        int rs = huff_decode(j, ac);
        int r = rs >> 4, s = rs & 15;
        if (s) {
            k += r;
            if (k > 63) break;
            blk[ZIGZAG[k]] = (int16_t)(extend(bits_get(j, s), s) * (1 << al));
        } else {
            if (r < 15) {
                j->eobrun = (1 << r) - 1;
                if (r) j->eobrun += (int)bits_get(j, r);
                break;
            }
            k += 15;
        }
    }
}

static void refine_coef(Jpeg* j, int16_t* coef, int p1, int m1) {
    if (bit1(j) && (*coef & p1) == 0) *coef = (int16_t)(*coef >= 0 ? *coef + p1 : *coef + m1);
}

static void decode_ac_refine(Jpeg* j, Comp* c, int16_t* blk, int ss, int se, int al) {
    int p1 = 1 << al, m1 = -(1 << al);
    int k = ss;
    const Huff* ac = &j->ac[c->ta];
    if (j->eobrun <= 0) {
        for (; k <= se; k++) {
            int rs = huff_decode(j, ac);
            int r = rs >> 4, s = rs & 15;
            if (s) {
                s = bit1(j) ? p1 : m1;
            } else if (r != 15) {
                j->eobrun = 1 << r;
                if (r) j->eobrun += (int)bits_get(j, r);
                break;
            }
            do {
                int16_t* coef = &blk[ZIGZAG[k]];
                if (*coef != 0) refine_coef(j, coef, p1, m1);
                else if (--r < 0) break;
                k++;
            } while (k <= se);
            if (s && k <= 63) blk[ZIGZAG[k]] = (int16_t)s;
        }
    }
    if (j->eobrun > 0) {
        for (; k <= se; k++) {
            int16_t* coef = &blk[ZIGZAG[k]];
            if (*coef != 0) refine_coef(j, coef, p1, m1);
        }
        j->eobrun--;
    }
}

// The restart marker after `interval` MCUs: the bit buffer and the predictions start over.
static void restart(Jpeg* j, Comp** sc, int ns) {
    j->acc = 0;
    j->bits = 0;
    j->marker_hit = false;
    j->eobrun = 0;
    for (int i = 0; i < ns; i++) sc[i]->dc_pred = 0;
    // Skip to the RSTn marker (garbage before it is ignored) and past it
    while (j->bp + 1 < j->bend) {
        if (j->bp[0] == 0xFF && j->bp[1] >= 0xD0 && j->bp[1] <= 0xD7) {
            j->bp += 2;
            return;
        }
        if (j->bp[0] == 0xFF && j->bp[1] != 0 && j->bp[1] != 0xFF) return; // another marker: leave it
        j->bp++;
    }
}

// One scan starting at p (after its header); returns the position after its entropy-coded data.
static size_t read_scan(Jpeg* j, size_t p, size_t hdr_end) {
    int ns = j->data[p];
    if (ns < 1 || ns > JPEG_MAX_COMPS || p + 1 + 2 * (size_t)ns + 3 > hdr_end) return jfail(j, CORRUPT), 0;
    Comp* sc[JPEG_MAX_COMPS];
    for (int i = 0; i < ns; i++) {
        int id = j->data[p + 1 + 2 * i], t = j->data[p + 2 + 2 * i];
        sc[i] = NULL;
        for (int k = 0; k < j->ncomp; k++)
            if (j->comp[k].id == id) sc[i] = &j->comp[k];
        if (!sc[i]) return jfail(j, CORRUPT), 0;
        sc[i]->td = t >> 4 & 3;
        sc[i]->ta = t & 3;
        sc[i]->dc_pred = 0;
    }
    size_t q = p + 1 + 2 * (size_t)ns;
    int ss = j->data[q], se = j->data[q + 1], ah = j->data[q + 2] >> 4, al = j->data[q + 2] & 15;
    if (!j->progressive) {
        ss = 0;
        se = 63;
        ah = al = 0;
    } else if (ss > se || se > 63 || (ss == 0 && se != 0) || (ss > 0 && ns != 1) || al > 13) {
        return jfail(j, CORRUPT), 0;
    }
    for (int i = 0; i < ns; i++) {
        bool need_dc = ss == 0 && ah == 0, need_ac = j->progressive ? ss > 0 : true;
        if ((need_dc && !j->dc[sc[i]->td].defined) || (need_ac && !j->ac[sc[i]->ta].defined))
            return jfail(j, CORRUPT), 0;
    }
    j->bp = j->data + hdr_end;
    j->bend = j->data + j->len;
    j->acc = 0;
    j->bits = 0;
    j->marker_hit = false;
    j->eobrun = 0;
    int interval = j->restart_interval, todo = interval;
    if (ns == 1) { // non-interleaved: the component's own blocks, row by row
        Comp* c = sc[0];
        int bx_n = (c->cw + 7) / 8, by_n = (c->ch + 7) / 8;
        for (int by = 0; by < by_n; by++)
            for (int bx = 0; bx < bx_n; bx++) {
                if (interval && todo == 0) {
                    restart(j, sc, ns);
                    todo = interval;
                }
                int16_t* blk = c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64;
                if (!j->progressive) decode_block_baseline(j, c, blk);
                else if (ss == 0) {
                    if (ah == 0) decode_dc_first(j, c, blk, al);
                    else decode_dc_refine(j, blk, al);
                } else if (ah == 0) decode_ac_first(j, c, blk, ss, se, al);
                else decode_ac_refine(j, c, blk, ss, se, al);
                todo--;
            }
    } else {
        for (int my = 0; my < j->mcuy; my++)
            for (int mx = 0; mx < j->mcux; mx++) {
                if (interval && todo == 0) {
                    restart(j, sc, ns);
                    todo = interval;
                }
                for (int i = 0; i < ns; i++) {
                    Comp* c = sc[i];
                    for (int v = 0; v < c->v; v++)
                        for (int h = 0; h < c->h; h++) {
                            size_t bi = (size_t)(my * c->v + v) * (size_t)c->bw + (size_t)(mx * c->h + h);
                            int16_t* blk = c->coef + bi * 64;
                            if (!j->progressive) decode_block_baseline(j, c, blk);
                            else if (ah == 0) decode_dc_first(j, c, blk, al);
                            else decode_dc_refine(j, blk, al);
                        }
                }
                todo--;
            }
    }
    // The next marker: skip the rest of the entropy-coded data
    const uint8_t* e = j->bp;
    while (e + 1 < j->bend && !(e[0] == 0xFF && e[1] != 0 && !(e[1] >= 0xD0 && e[1] <= 0xD7) && e[1] != 0xFF)) e++;
    return (size_t)(e - j->data);
}

// --- Reconstruction ---------------------------------------------------------------------------

#define CONST_BITS 13
#define PASS1_BITS 2
#define FIX_0_298631336 2446
#define FIX_0_390180644 3196
#define FIX_0_541196100 4433
#define FIX_0_765366865 6270
#define FIX_0_899976223 7373
#define FIX_1_175875602 9633
#define FIX_1_501321110 12299
#define FIX_1_847759065 15137
#define FIX_1_961570560 16069
#define FIX_2_053119869 16819
#define FIX_2_562915447 20995
#define FIX_3_072711026 25172
#define DESCALE(x, n) (((x) + (1 << ((n)-1))) >> (n))

static inline uint8_t clamp255(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

// libjpeg's jpeg_idct_islow: dequantize, two 1-D passes, level shift and clamp.
static void idct_islow(const int16_t* in, const uint16_t* q, uint8_t* out, int stride) {
    int ws[64];
    for (int c = 0; c < 8; c++) {
        const int16_t* ip = in + c;
        const uint16_t* qp = q + c;
        int* wp = ws + c;
        if (ip[8] == 0 && ip[16] == 0 && ip[24] == 0 && ip[32] == 0 && ip[40] == 0 && ip[48] == 0 && ip[56] == 0) {
            int dc = (ip[0] * qp[0]) * (1 << PASS1_BITS);
            for (int r = 0; r < 8; r++) wp[r * 8] = dc;
            continue;
        }
        int z2 = ip[16] * qp[16], z3 = ip[48] * qp[48];
        int z1 = (z2 + z3) * FIX_0_541196100;
        int tmp2 = z1 + z3 * -FIX_1_847759065;
        int tmp3 = z1 + z2 * FIX_0_765366865;
        z2 = ip[0] * qp[0];
        z3 = ip[32] * qp[32];
        int tmp0 = (z2 + z3) * (1 << CONST_BITS);
        int tmp1 = (z2 - z3) * (1 << CONST_BITS);
        int tmp10 = tmp0 + tmp3, tmp13 = tmp0 - tmp3, tmp11 = tmp1 + tmp2, tmp12 = tmp1 - tmp2;
        tmp0 = ip[56] * qp[56];
        tmp1 = ip[40] * qp[40];
        tmp2 = ip[24] * qp[24];
        tmp3 = ip[8] * qp[8];
        z1 = tmp0 + tmp3;
        z2 = tmp1 + tmp2;
        z3 = tmp0 + tmp2;
        int z4 = tmp1 + tmp3;
        int z5 = (z3 + z4) * FIX_1_175875602;
        tmp0 *= FIX_0_298631336;
        tmp1 *= FIX_2_053119869;
        tmp2 *= FIX_3_072711026;
        tmp3 *= FIX_1_501321110;
        z1 *= -FIX_0_899976223;
        z2 *= -FIX_2_562915447;
        z3 *= -FIX_1_961570560;
        z4 *= -FIX_0_390180644;
        z3 += z5;
        z4 += z5;
        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;
        wp[0] = DESCALE(tmp10 + tmp3, CONST_BITS - PASS1_BITS);
        wp[56] = DESCALE(tmp10 - tmp3, CONST_BITS - PASS1_BITS);
        wp[8] = DESCALE(tmp11 + tmp2, CONST_BITS - PASS1_BITS);
        wp[48] = DESCALE(tmp11 - tmp2, CONST_BITS - PASS1_BITS);
        wp[16] = DESCALE(tmp12 + tmp1, CONST_BITS - PASS1_BITS);
        wp[40] = DESCALE(tmp12 - tmp1, CONST_BITS - PASS1_BITS);
        wp[24] = DESCALE(tmp13 + tmp0, CONST_BITS - PASS1_BITS);
        wp[32] = DESCALE(tmp13 - tmp0, CONST_BITS - PASS1_BITS);
    }
    for (int r = 0; r < 8; r++) {
        const int* wp = ws + r * 8;
        uint8_t* op = out + (size_t)r * (size_t)stride;
        if (wp[1] == 0 && wp[2] == 0 && wp[3] == 0 && wp[4] == 0 && wp[5] == 0 && wp[6] == 0 && wp[7] == 0) {
            uint8_t v = clamp255(DESCALE(wp[0], PASS1_BITS + 3) + 128);
            for (int c = 0; c < 8; c++) op[c] = v;
            continue;
        }
        int z2 = wp[2], z3 = wp[6];
        int z1 = (z2 + z3) * FIX_0_541196100;
        int tmp2 = z1 + z3 * -FIX_1_847759065;
        int tmp3 = z1 + z2 * FIX_0_765366865;
        int tmp0 = (wp[0] + wp[4]) * (1 << CONST_BITS);
        int tmp1 = (wp[0] - wp[4]) * (1 << CONST_BITS);
        int tmp10 = tmp0 + tmp3, tmp13 = tmp0 - tmp3, tmp11 = tmp1 + tmp2, tmp12 = tmp1 - tmp2;
        tmp0 = wp[7];
        tmp1 = wp[5];
        tmp2 = wp[3];
        tmp3 = wp[1];
        z1 = tmp0 + tmp3;
        z2 = tmp1 + tmp2;
        z3 = tmp0 + tmp2;
        int z4 = tmp1 + tmp3;
        int z5 = (z3 + z4) * FIX_1_175875602;
        tmp0 *= FIX_0_298631336;
        tmp1 *= FIX_2_053119869;
        tmp2 *= FIX_3_072711026;
        tmp3 *= FIX_1_501321110;
        z1 *= -FIX_0_899976223;
        z2 *= -FIX_2_562915447;
        z3 *= -FIX_1_961570560;
        z4 *= -FIX_0_390180644;
        z3 += z5;
        z4 += z5;
        tmp0 += z1 + z3;
        tmp1 += z2 + z4;
        tmp2 += z2 + z3;
        tmp3 += z1 + z4;
        const int sh = CONST_BITS + PASS1_BITS + 3;
        op[0] = clamp255(DESCALE(tmp10 + tmp3, sh) + 128);
        op[7] = clamp255(DESCALE(tmp10 - tmp3, sh) + 128);
        op[1] = clamp255(DESCALE(tmp11 + tmp2, sh) + 128);
        op[6] = clamp255(DESCALE(tmp11 - tmp2, sh) + 128);
        op[2] = clamp255(DESCALE(tmp12 + tmp1, sh) + 128);
        op[5] = clamp255(DESCALE(tmp12 - tmp1, sh) + 128);
        op[3] = clamp255(DESCALE(tmp13 + tmp0, sh) + 128);
        op[4] = clamp255(DESCALE(tmp13 - tmp0, sh) + 128);
    }
}

// A component plane at full resolution (width x height), from its cw x ch samples (stride sw), as libjpeg's
// upsampler: fancy for 2:1 horizontal and/or vertical (when the component is wider than 2 samples), else replication.
static void upsample(const Jpeg* j, const Comp* c, const uint8_t* src, int sw, uint8_t* dst) {
    int fx = j->hmax / c->h, fy = j->vmax / c->v;
    int W = j->width, H = j->height, cw = c->cw, ch = c->ch;
    bool exact = j->hmax % c->h == 0 && j->vmax % c->v == 0;
    if (fx == 1 && fy == 1 && exact) {
        for (int y = 0; y < H; y++) memcpy(dst + (size_t)y * W, src + (size_t)y * sw, (size_t)W);
        return;
    }
    bool fancy = exact && ((fx == 2 && fy == 1 && cw > 2) || (fx == 1 && fy == 2) || (fx == 2 && fy == 2 && cw > 2));
    if (!fancy) { // box replication (libjpeg's int_upsample; other ratios are rounded the same way)
        for (int y = 0; y < H; y++) {
            int sy = (int)((long long)y * c->v / j->vmax);
            if (sy >= ch) sy = ch - 1;
            const uint8_t* row = src + (size_t)sy * sw;
            uint8_t* o = dst + (size_t)y * W;
            for (int x = 0; x < W; x++) {
                int sx = (int)((long long)x * c->h / j->hmax);
                o[x] = row[sx < cw ? sx : cw - 1];
            }
        }
        return;
    }
    uint8_t* line = malloc((size_t)cw * 2 + 8);
    int* colsum = malloc(sizeof(int) * ((size_t)cw + 2));
    if (!line || !colsum) {
        free(line);
        free(colsum);
        return;
    }
    for (int y = 0; y < H; y++) {
        uint8_t* o = dst + (size_t)y * W;
        int sy = fy == 2 ? y / 2 : y;
        if (sy >= ch) sy = ch - 1;
        const uint8_t* r0 = src + (size_t)sy * sw;
        if (fy == 1) {
            if (fx == 1) {
                memcpy(o, r0, (size_t)W);
                continue;
            }
            // h2v1_fancy_upsample
            uint8_t* out = line;
            int v = r0[0];
            *out++ = (uint8_t)v;
            *out++ = (uint8_t)((v * 3 + r0[1] + 2) >> 2);
            for (int i = 1; i < cw - 1; i++) {
                v = r0[i] * 3;
                *out++ = (uint8_t)((v + r0[i - 1] + 1) >> 2);
                *out++ = (uint8_t)((v + r0[i + 1] + 2) >> 2);
            }
            v = r0[cw - 1];
            *out++ = (uint8_t)((v * 3 + r0[cw - 2] + 1) >> 2);
            *out++ = (uint8_t)v;
            memcpy(o, line, (size_t)W);
            continue;
        }
        // Vertical neighbor: the row above for the upper output row, below for the lower (edges replicated)
        bool upper = (y & 1) == 0;
        int ny = upper ? sy - 1 : sy + 1;
        if (ny < 0) ny = 0;
        if (ny >= ch) ny = ch - 1;
        const uint8_t* r1 = src + (size_t)ny * sw;
        if (fx == 1) { // h1v2_fancy_upsample
            int bias = upper ? 1 : 2;
            for (int x = 0; x < W; x++) o[x] = (uint8_t)((r0[x] * 3 + r1[x] + bias) >> 2);
            continue;
        }
        // h2v2_fancy_upsample
        for (int i = 0; i < cw; i++) colsum[i] = r0[i] * 3 + r1[i];
        uint8_t* out = line;
        int thiscol = colsum[0], nextcol = colsum[1], lastcol;
        *out++ = (uint8_t)((thiscol * 4 + 8) >> 4);
        *out++ = (uint8_t)((thiscol * 3 + nextcol + 7) >> 4);
        lastcol = thiscol;
        thiscol = nextcol;
        for (int i = 2; i < cw; i++) {
            nextcol = colsum[i];
            *out++ = (uint8_t)((thiscol * 3 + lastcol + 8) >> 4);
            *out++ = (uint8_t)((thiscol * 3 + nextcol + 7) >> 4);
            lastcol = thiscol;
            thiscol = nextcol;
        }
        *out++ = (uint8_t)((thiscol * 3 + lastcol + 8) >> 4);
        *out++ = (uint8_t)((thiscol * 4 + 7) >> 4);
        memcpy(o, line, (size_t)W);
    }
    free(line);
    free(colsum);
}

static uint8_t* reconstruct(Jpeg* j) {
    int W = j->width, H = j->height;
    uint8_t* planes[JPEG_MAX_COMPS] = { NULL };
    uint8_t* out = NULL;
    bool ok = true;
    for (int i = 0; i < j->ncomp && ok; i++) {
        Comp* c = &j->comp[i];
        if (!j->qt_defined[c->tq]) {
            jfail(j, CORRUPT);
            ok = false;
            break;
        }
        int sw = c->bw * 8;
        uint8_t* samples = malloc((size_t)sw * (size_t)c->bh * 8);
        planes[i] = malloc((size_t)W * (size_t)H);
        if (!samples || !planes[i]) {
            free(samples);
            jfail(j, N_("Memória insuficiente para a imagem."));
            ok = false;
            break;
        }
        int by_n = (c->ch + 7) / 8, bx_n = (c->cw + 7) / 8;
        for (int by = 0; by < by_n; by++)
            for (int bx = 0; bx < bx_n; bx++)
                idct_islow(c->coef + ((size_t)by * (size_t)c->bw + (size_t)bx) * 64, j->qt[c->tq],
                           samples + (size_t)by * 8 * (size_t)sw + (size_t)bx * 8, sw);
        upsample(j, c, samples, sw, planes[i]);
        free(samples);
    }
    if (ok) out = malloc((size_t)W * (size_t)H * 4);
    if (ok && !out) jfail(j, N_("Memória insuficiente para a imagem."));
    if (ok && out) {
        // Color: JFIF/default YCbCr; Adobe transform 0 or component ids 'R','G','B' = RGB; 4 components CMYK or YCCK
        bool rgb = j->ncomp == 3 && (j->adobe_transform == 0 ||
                                     (j->adobe_transform < 0 && !j->jfif && j->comp[0].id == 'R' && j->comp[1].id == 'G' &&
                                      j->comp[2].id == 'B'));
        bool ycck = j->ncomp == 4 && j->adobe_transform == 2;
        jpeg_tables_init();
        const int *cr_r = g_cr_r, *cb_b = g_cb_b, *cr_g = g_cr_g, *cb_g = g_cb_g;
        size_t n = (size_t)W * (size_t)H;
        for (size_t p = 0; p < n; p++) {
            uint8_t* o = out + p * 4;
            if (j->ncomp == 1) {
                o[0] = o[1] = o[2] = planes[0][p];
            } else if (j->ncomp == 3) {
                int y = planes[0][p], cb = planes[1][p], cr = planes[2][p];
                if (rgb) {
                    o[0] = (uint8_t)y;
                    o[1] = (uint8_t)cb;
                    o[2] = (uint8_t)cr;
                } else {
                    o[0] = clamp255(y + cr_r[cr]);
                    o[1] = clamp255(y + ((cb_g[cb] + cr_g[cr]) >> 16));
                    o[2] = clamp255(y + cb_b[cb]);
                }
            } else {
                int c0 = planes[0][p], c1 = planes[1][p], c2 = planes[2][p], k = planes[3][p];
                if (ycck) { // YCCK -> CMYK (libjpeg's ycck_cmyk_convert)
                    int y = c0;
                    c0 = 255 - clamp255(y + cr_r[c2]);
                    c1 = 255 - clamp255(y + ((cb_g[c1] + cr_g[c2]) >> 16));
                    c2 = 255 - clamp255(y + cb_b[planes[1][p]]);
                }
                // Adobe files store inverted CMYK: the ink values are already 255 - x
                o[0] = (uint8_t)(c0 * k / 255);
                o[1] = (uint8_t)(c1 * k / 255);
                o[2] = (uint8_t)(c2 * k / 255);
            }
            o[3] = 255;
        }
    }
    for (int i = 0; i < JPEG_MAX_COMPS; i++) free(planes[i]);
    return ok ? out : (free(out), NULL);
}

uint8_t* jpeg_decode_rgba(const uint8_t* data, size_t len, int* width, int* height, char* err, size_t err_cap) {
    Jpeg* j = calloc(1, sizeof *j);
    if (!j) {
        if (err && err_cap) snprintf(err, err_cap, "%s", N_("Memória insuficiente para a imagem."));
        return NULL;
    }
    j->data = data;
    j->len = len;
    j->err = err;
    j->err_cap = err_cap;
    j->adobe_transform = -1;
    uint8_t* result = NULL;
    bool ok = len >= 4 && data[0] == 0xFF && data[1] == 0xD8;
    if (!ok) jfail(j, N_("Não é um arquivo JPEG."));
    bool frame = false, scanned = false;
    size_t p = 2;
    while (ok) {
        while (p < len && data[p] != 0xFF) p++; // between segments: tolerate junk
        while (p < len && data[p] == 0xFF) p++;
        if (p >= len) break;
        int m = data[p++];
        if (m == 0xD9) break;                         // EOI
        if (m == 0xD8 || (m >= 0xD0 && m <= 0xD7) || m == 0x01) continue; // no length
        int seg = u16at(j, p);
        if (seg < 2 || p + (size_t)seg > len) {
            if (scanned) break; // a truncated tail after the image data: keep what was decoded
            ok = jfail(j, CORRUPT);
            break;
        }
        size_t body = p + 2, end = p + (size_t)seg;
        switch (m) {
        case 0xC0:
        case 0xC1:
        case 0xC2:
            if (frame) {
                ok = jfail(j, CORRUPT);
                break;
            }
            j->progressive = m == 0xC2;
            ok = read_sof(j, body, end);
            frame = true;
            break;
        case 0xC3: case 0xC5: case 0xC6: case 0xC7: case 0xC9: case 0xCA: case 0xCB: case 0xCD: case 0xCE: case 0xCF:
            ok = jfail(j, UNSUPPORTED);
            break;
        case 0xC4: ok = read_dht(j, body, end); break;
        case 0xDB: ok = read_dqt(j, body, end); break;
        case 0xDD: j->restart_interval = u16at(j, body); break;
        case 0xE0:
            if (end - body >= 5 && memcmp(data + body, "JFIF\0", 5) == 0) j->jfif = true;
            break;
        case 0xEE:
            if (end - body >= 12 && memcmp(data + body, "Adobe", 5) == 0) j->adobe_transform = data[body + 11];
            break;
        case 0xDA: {
            if (!frame) {
                ok = jfail(j, CORRUPT);
                break;
            }
            size_t next = read_scan(j, body, end);
            if (!next) {
                ok = false;
                break;
            }
            scanned = true;
            p = next;
            continue;
        }
        default: break; // APPn, COM, DNL...
        }
        p = end;
    }
    if (ok && !scanned) ok = jfail(j, N_("JPEG sem dados de imagem."));
    if (ok) result = reconstruct(j);
    if (result) {
        *width = j->width;
        *height = j->height;
    }
    for (int i = 0; i < JPEG_MAX_COMPS; i++) free(j->comp[i].coef);
    free(j);
    return result;
}

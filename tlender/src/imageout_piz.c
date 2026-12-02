// OpenEXR's PIZ compression (ImfPizCompressor): the used 16-bit values mapped to a dense range by a bitmap, a Haar
// wavelet per channel (14-bit or 16-bit variant by the range), then OpenEXR's Huffman coder with zero runs in the
// code table and a run-length pseudo symbol in the data.
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define BITMAP_SIZE 8192
#define USHORT_RANGE 65536
#define HUF_ENCSIZE (65536 + 1)
#define SHORT_ZEROCODE_RUN 59
#define LONG_ZEROCODE_RUN 63
#define SHORTEST_LONG_RUN (2 + LONG_ZEROCODE_RUN - SHORT_ZEROCODE_RUN)
#define LONGEST_LONG_RUN (255 + SHORTEST_LONG_RUN)

// --- Wavelet -------------------------------------------------------------------------------------------------------
static inline void wenc14(uint16_t a, uint16_t b, uint16_t* l, uint16_t* h) {
    int16_t as = (int16_t)a, bs = (int16_t)b;
    int16_t ms = (int16_t)((as + bs) >> 1);
    int16_t ds = (int16_t)(as - bs);
    *l = (uint16_t)ms;
    *h = (uint16_t)ds;
}

static inline void wenc16(uint16_t a, uint16_t b, uint16_t* l, uint16_t* h) {
    int ao = (a + 32768) & 65535;
    int m = (ao + b) >> 1;
    int d = ao - b;
    if (d < 0) m = (m + 32768) & 65535;
    d &= 65535;
    *l = (uint16_t)m;
    *h = (uint16_t)d;
}

static void wav2_encode(uint16_t* in, int nx, int ox, int ny, int oy, uint16_t mx) {
    int w14 = mx < (1 << 14);
    int n = nx > ny ? ny : nx;
    int p = 1, p2 = 2;
    uint16_t i00, i01, i10, i11;
#define WENC(a, b, l, h) (w14 ? wenc14(a, b, l, h) : wenc16(a, b, l, h))
    while (p2 <= n) {
        uint16_t* py = in;
        uint16_t* ey = in + oy * (ny - p2);
        int oy1 = oy * p, oy2 = oy * p2, ox1 = ox * p, ox2 = ox * p2;
        for (; py <= ey; py += oy2) {
            uint16_t* px = py;
            uint16_t* ex = py + ox * (nx - p2);
            for (; px <= ex; px += ox2) {
                uint16_t* p01 = px + ox1;
                uint16_t* p10 = px + oy1;
                uint16_t* p11 = p10 + ox1;
                WENC(*px, *p01, &i00, &i01);
                WENC(*p10, *p11, &i10, &i11);
                WENC(i00, i10, px, p10);
                WENC(i01, i11, p01, p11);
            }
            if (nx & p) { // odd column
                uint16_t* p10 = px + oy1;
                WENC(*px, *p10, &i00, p10);
                *px = i00;
            }
        }
        if (ny & p) { // odd line
            uint16_t* px = py;
            uint16_t* ex = py + ox * (nx - p2);
            for (; px <= ex; px += ox2) {
                uint16_t* p01 = px + ox1;
                WENC(*px, *p01, &i00, p01);
                *px = i00;
            }
        }
        p = p2;
        p2 <<= 1;
    }
#undef WENC
}

// --- Huffman -------------------------------------------------------------------------------------------------------
typedef struct HBits {
    uint8_t* out;
    uint64_t c;
    int lc;
} HBits;

static inline void out_bits(HBits* b, int n, uint64_t bits) {
    // never more than 58 + 7 bits pending: flush before a long code
    if (b->lc + n > 64) {
        while (b->lc >= 8) *b->out++ = (uint8_t)(b->c >> (b->lc -= 8));
    }
    b->c = (b->c << n) | bits;
    b->lc += n;
    while (b->lc >= 8) *b->out++ = (uint8_t)(b->c >> (b->lc -= 8));
}

static inline int hlen(uint64_t code) { return (int)(code & 63); }
static inline uint64_t hcode(uint64_t code) { return code >> 6; }

typedef struct HeapItem {
    uint64_t f;
    int sym;
} HeapItem;

static void heap_down(HeapItem* h, int n, int i) {
    for (;;) {
        int l = 2 * i + 1, r = l + 1, m = i;
        if (l < n && (h[l].f < h[m].f || (h[l].f == h[m].f && h[l].sym < h[m].sym))) m = l;
        if (r < n && (h[r].f < h[m].f || (h[r].f == h[m].f && h[r].sym < h[m].sym))) m = r;
        if (m == i) return;
        HeapItem t = h[i];
        h[i] = h[m];
        h[m] = t;
        i = m;
    }
}

// Code lengths like hufBuildEncTable (merge the two rarest, lengthen both lists), then the canonical table:
// freq[i] becomes (code << 6) | length.
static bool build_table(uint64_t* freq, int* im_out, int* iM_out) {
    int* hlink = malloc(HUF_ENCSIZE * sizeof(int));
    HeapItem* heap = malloc(HUF_ENCSIZE * sizeof(HeapItem));
    uint64_t* scode = calloc(HUF_ENCSIZE, sizeof(uint64_t));
    if (!hlink || !heap || !scode) {
        free(hlink);
        free(heap);
        free(scode);
        return false;
    }
    int im = 0, iM = 0, nf = 0;
    while (!freq[im]) im++;
    for (int i = im; i < HUF_ENCSIZE; i++) {
        hlink[i] = i;
        if (freq[i]) {
            heap[nf++] = (HeapItem){ freq[i], i };
            iM = i;
        }
    }
    iM++; // the run-length pseudo symbol
    freq[iM] = 1;
    hlink[iM] = iM;
    heap[nf++] = (HeapItem){ 1, iM };
    for (int i = nf / 2 - 1; i >= 0; i--) heap_down(heap, nf, i);
    while (nf > 1) {
        int mm = heap[0].sym;
        heap[0] = heap[--nf];
        heap_down(heap, nf, 0);
        int m = heap[0].sym;
        freq[m] += freq[mm];
        heap[0].f = freq[m];
        heap_down(heap, nf, 0);
        for (int j = m;; j = hlink[j]) {
            scode[j]++;
            if (hlink[j] == j) {
                hlink[j] = mm;
                break;
            }
        }
        for (int j = mm;; j = hlink[j]) {
            scode[j]++;
            if (hlink[j] == j) break;
        }
    }
    bool ok = true;
    uint64_t n[59] = { 0 };
    for (int i = 0; i < HUF_ENCSIZE; i++) {
        if (scode[i] > 58) ok = false;
        else n[scode[i]]++;
    }
    uint64_t c = 0;
    for (int i = 58; i > 0; i--) {
        uint64_t nc = (c + n[i]) >> 1;
        n[i] = c;
        c = nc;
    }
    for (int i = 0; i < HUF_ENCSIZE; i++) {
        int l = (int)scode[i];
        freq[i] = l > 0 && l <= 58 ? (uint64_t)l | (n[l]++ << 6) : 0;
    }
    free(hlink);
    free(heap);
    free(scode);
    *im_out = im;
    *iM_out = iM;
    return ok;
}

static void pack_table(const uint64_t* code, int im, int iM, HBits* b) {
    for (; im <= iM; im++) {
        int l = hlen(code[im]);
        if (l == 0) {
            int zerun = 1;
            while (im < iM && zerun < LONGEST_LONG_RUN) {
                if (hlen(code[im + 1]) > 0) break;
                im++;
                zerun++;
            }
            if (zerun >= 2) {
                if (zerun >= SHORTEST_LONG_RUN) {
                    out_bits(b, 6, LONG_ZEROCODE_RUN);
                    out_bits(b, 8, (uint64_t)(zerun - SHORTEST_LONG_RUN));
                } else {
                    out_bits(b, 6, (uint64_t)(SHORT_ZEROCODE_RUN + zerun - 2));
                }
                continue;
            }
        }
        out_bits(b, 6, (uint64_t)l);
    }
    if (b->lc > 0) {
        *b->out++ = (uint8_t)(b->c << (8 - b->lc));
        b->lc = 0;
        b->c = 0;
    }
}

static inline void send_code(HBits* b, uint64_t s, int run, uint64_t rc) {
    if (hlen(s) + hlen(rc) + 8 < hlen(s) * run) {
        out_bits(b, hlen(s), hcode(s));
        out_bits(b, hlen(rc), hcode(rc));
        out_bits(b, 8, (uint64_t)run);
    } else {
        while (run-- >= 0) out_bits(b, hlen(s), hcode(s));
    }
}

static void put_le32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

// hufCompress: 20-byte header (im, iM, table length, bit count, 0), the packed table, the codes. Returns the length.
static size_t huf_compress(const uint16_t* raw, size_t n, uint8_t* out, bool* ok) {
    uint64_t* freq = calloc(HUF_ENCSIZE, sizeof(uint64_t));
    if (!freq) {
        *ok = false;
        return 0;
    }
    for (size_t i = 0; i < n; i++) freq[raw[i]]++;
    int im, iM;
    if (!build_table(freq, &im, &iM)) *ok = false;
    HBits b = { out + 20, 0, 0 };
    pack_table(freq, im, iM, &b);
    uint8_t* data = b.out;
    size_t table_len = (size_t)(data - (out + 20));
    int s = raw[0], cs = 0;
    for (size_t i = 1; i < n; i++) {
        if (s == raw[i] && cs < 255) {
            cs++;
        } else {
            send_code(&b, freq[s], cs, freq[iM]);
            cs = 0;
        }
        s = raw[i];
    }
    send_code(&b, freq[s], cs, freq[iM]);
    uint64_t nbits = (uint64_t)(b.out - data) * 8 + (uint64_t)b.lc;
    if (b.lc) *b.out++ = (uint8_t)(b.c << (8 - b.lc));
    put_le32(out, (uint32_t)im);
    put_le32(out + 4, (uint32_t)iM);
    put_le32(out + 8, (uint32_t)table_len);
    put_le32(out + 12, (uint32_t)nbits);
    put_le32(out + 16, 0);
    free(freq);
    return (size_t)(b.out - out);
}

// chan[k]: the k-th channel's words for every row of the block (w * words_per_px[k] per row), rows rows.
uint8_t* exr_piz_compress(const uint16_t* const* chan, const int* words_per_px, int nchan, int w, int rows,
                          size_t* out_len) {
    size_t total = 0;
    for (int k = 0; k < nchan; k++) total += (size_t)w * rows * words_per_px[k];
    uint16_t* tmp = malloc(total * sizeof(uint16_t));
    uint8_t* bitmap = calloc(BITMAP_SIZE, 1);
    uint16_t* lut = malloc(USHORT_RANGE * sizeof(uint16_t));
    // worst case of the Huffman data: 58 bits per symbol, plus the table and the bitmap
    size_t cap = total * 8 + 65536 + BITMAP_SIZE + 64;
    uint8_t* out = malloc(cap);
    if (!tmp || !bitmap || !lut || !out) {
        free(tmp);
        free(bitmap);
        free(lut);
        free(out);
        return NULL;
    }
    size_t pos = 0;
    for (int k = 0; k < nchan; k++) {
        size_t m = (size_t)w * rows * words_per_px[k];
        memcpy(tmp + pos, chan[k], m * sizeof(uint16_t));
        pos += m;
    }
    for (size_t i = 0; i < total; i++) bitmap[tmp[i] >> 3] |= (uint8_t)(1 << (tmp[i] & 7));
    bitmap[0] &= ~1; // zero is implied
    int mn = BITMAP_SIZE - 1, mx = 0;
    for (int i = 0; i < BITMAP_SIZE; i++)
        if (bitmap[i]) {
            if (mn > i) mn = i;
            if (mx < i) mx = i;
        }
    int k = 0;
    for (int i = 0; i < USHORT_RANGE; i++) lut[i] = (uint16_t)(i == 0 || (bitmap[i >> 3] & (1 << (i & 7))) ? k++ : 0);
    uint16_t max_value = (uint16_t)(k - 1);
    for (size_t i = 0; i < total; i++) tmp[i] = lut[tmp[i]];
    uint8_t* o = out;
    o[0] = (uint8_t)mn;
    o[1] = (uint8_t)(mn >> 8);
    o[2] = (uint8_t)mx;
    o[3] = (uint8_t)(mx >> 8);
    o += 4;
    if (mn <= mx) {
        memcpy(o, bitmap + mn, (size_t)(mx - mn + 1));
        o += mx - mn + 1;
    }
    pos = 0;
    for (int c = 0; c < nchan; c++) {
        int size = words_per_px[c];
        for (int j = 0; j < size; j++) wav2_encode(tmp + pos + j, w, size, rows, w * size, max_value);
        pos += (size_t)w * rows * size;
    }
    bool ok = true;
    size_t len = total ? huf_compress(tmp, total, o + 4, &ok) : 0;
    put_le32(o, (uint32_t)len);
    o += 4 + len;
    free(tmp);
    free(bitmap);
    free(lut);
    if (!ok) {
        free(out);
        return NULL;
    }
    *out_len = (size_t)(o - out);
    return out;
}

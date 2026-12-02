// WebP in (image_read.h): the RIFF container (simple and extended: VP8X with ALPH, the first frame of an animation), the
// lossless bitstream (VP8L, RFC 9649: transforms, color cache, meta prefix codes, LZ77) and the lossy one (VP8 key frames,
// RFC 6386: boolean entropy decoder, intra prediction, the 4 x 4 DCT / WHT, both loop filters), with libwebp's YUV to RGB
// conversion and "fancy" chroma upsampling (what WebPDecodeRGBA gives). The tables are the specification's data.
#include "image_read.h"

#include <stdlib.h>
#include <string.h>

#include "i18n.h"

#include "image_webp_tables.inc"

static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// ===========================================================================
// VP8L
// ===========================================================================

typedef struct BitR {
    const uint8_t* d;
    size_t n, pos; // byte position of the next refill
    uint64_t buf;
    int cnt;
    bool eos;
} BitR;

static void br_init(BitR* b, const uint8_t* d, size_t n) {
    memset(b, 0, sizeof *b);
    b->d = d, b->n = n;
}

static void br_fill(BitR* b) {
    while (b->cnt <= 56) {
        if (b->pos < b->n) b->buf |= (uint64_t)b->d[b->pos] << b->cnt;
        else if (b->pos > b->n + 8) b->eos = true;
        b->pos++;
        b->cnt += 8;
    }
}

static uint32_t br_peek(BitR* b, int n) {
    if (b->cnt < n) br_fill(b);
    return (uint32_t)(b->buf & ((1ull << n) - 1));
}

static void br_skip(BitR* b, int n) {
    b->buf >>= n;
    b->cnt -= n;
}

static uint32_t br_read(BitR* b, int n) {
    if (n == 0) return 0;
    uint32_t v = br_peek(b, n);
    br_skip(b, n);
    return v;
}

#define HT_BITS 10

typedef struct Huff {
    uint16_t fast[1 << HT_BITS]; // symbol | len << 12 (len 0: not in the table)
    uint16_t* sym;               // symbols sorted by code
    int first[16], count[16], start[16];
    int single;                  // a code of one symbol (no bits), -1 otherwise
    int nsym;
} Huff;

static void huff_free(Huff* h) {
    free(h->sym);
    h->sym = NULL;
}

static bool huff_build(Huff* h, const uint8_t* len, int n) {
    memset(h, 0, sizeof *h);
    h->single = -1;
    int nonzero = 0, last = 0;
    for (int i = 0; i < n; i++)
        if (len[i]) nonzero++, last = i, h->count[len[i]]++;
    h->nsym = n;
    if (nonzero == 0) { // an empty code: symbol 0 for nothing (only valid when never used)
        h->single = 0;
        return true;
    }
    if (nonzero == 1) {
        h->single = last;
        return true;
    }
    h->sym = malloc(sizeof(uint16_t) * (size_t)nonzero);
    if (!h->sym) return false;
    // canonical codes: by length, then by symbol
    int code = 0, idx = 0, next[16];
    for (int l = 1; l < 16; l++) {
        code = l == 1 ? 0 : (code + h->count[l - 1]) << 1;
        h->first[l] = code;
        h->start[l] = next[l] = idx;
        idx += h->count[l];
    }
    for (int i = 0; i < n; i++)
        if (len[i]) h->sym[next[len[i]]++] = (uint16_t)i;
    // over-subscribed codes are refused
    long long kraft = 0;
    for (int l = 1; l < 16; l++) kraft += (long long)h->count[l] << (15 - l);
    if (kraft > (1ll << 15)) {
        huff_free(h);
        return false;
    }
    for (int l = 1; l <= HT_BITS; l++)
        for (int k = 0; k < h->count[l]; k++) {
            int c = h->first[l] + k, rev = 0;
            for (int b = 0; b < l; b++) rev |= ((c >> b) & 1) << (l - 1 - b);
            uint16_t e = (uint16_t)(h->sym[h->start[l] + k] | l << 12);
            for (int f = rev; f < (1 << HT_BITS); f += 1 << l) h->fast[f] = e;
        }
    return true;
}

static int huff_read(BitR* b, const Huff* h) {
    if (h->single >= 0) return h->single;
    uint32_t pk = br_peek(b, 15);
    uint16_t e = h->fast[pk & ((1 << HT_BITS) - 1)];
    if (e >> 12) {
        br_skip(b, e >> 12);
        return e & 0xfff;
    }
    int code = 0;
    for (int l = 1; l < 16; l++) {
        code = code << 1 | (int)((pk >> (l - 1)) & 1);
        int k = code - h->first[l];
        if (k >= 0 && k < h->count[l]) {
            br_skip(b, l);
            return h->sym[h->start[l] + k];
        }
    }
    return -1;
}

static const uint8_t CL_ORDER[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

static bool read_code(BitR* b, int alphabet, Huff* h) {
    uint8_t* len = calloc((size_t)alphabet, 1);
    if (!len) return false;
    bool ok = true;
    if (br_read(b, 1)) { // simple code: one or two symbols
        int ns = (int)br_read(b, 1) + 1, first8 = (int)br_read(b, 1);
        int s0 = (int)br_read(b, first8 ? 8 : 1);
        if (s0 < alphabet) len[s0] = 1;
        if (ns == 2) {
            int s1 = (int)br_read(b, 8);
            if (s1 < alphabet) len[s1] = 1;
        }
        if (ns == 1) { // one symbol: zero bits
            ok = huff_build(h, len, alphabet);
            h->single = s0 < alphabet ? s0 : 0;
            free(len);
            return ok;
        }
    } else {
        uint8_t cl[19] = { 0 };
        int ncl = 4 + (int)br_read(b, 4);
        for (int i = 0; i < ncl && i < 19; i++) cl[CL_ORDER[i]] = (uint8_t)br_read(b, 3);
        Huff clh;
        if (!huff_build(&clh, cl, 19)) {
            free(len);
            return false;
        }
        int max_sym = alphabet;
        if (br_read(b, 1)) {
            int nb = 2 + 2 * (int)br_read(b, 3);
            max_sym = 2 + (int)br_read(b, nb);
            if (max_sym > alphabet) ok = false;
        }
        int prev = 8, s = 0;
        while (ok && s < alphabet) {
            if (max_sym-- == 0) break;
            int c = huff_read(b, &clh);
            if (c < 0) {
                ok = false;
                break;
            }
            if (c < 16) {
                len[s++] = (uint8_t)c;
                if (c) prev = c;
            } else {
                int rep = c == 16 ? 3 + (int)br_read(b, 2) : c == 17 ? 3 + (int)br_read(b, 3) : 11 + (int)br_read(b, 7);
                int v = c == 16 ? prev : 0;
                if (s + rep > alphabet) {
                    ok = false;
                    break;
                }
                while (rep--) len[s++] = (uint8_t)v;
            }
        }
        huff_free(&clh);
    }
    if (ok) ok = huff_build(h, len, alphabet);
    free(len);
    return ok;
}

typedef struct Group {
    Huff h[5]; // green (+ lengths + cache), red, blue, alpha, distance
} Group;

static const int8_t DIST_MAP[120][2] = {
    { 0, 1 },  { 1, 0 },  { 1, 1 },  { -1, 1 }, { 0, 2 },  { 2, 0 },  { 1, 2 },  { -1, 2 }, { 2, 1 },  { -2, 1 },
    { 2, 2 },  { -2, 2 }, { 0, 3 },  { 3, 0 },  { 1, 3 },  { -1, 3 }, { 3, 1 },  { -3, 1 }, { 2, 3 },  { -2, 3 },
    { 3, 2 },  { -3, 2 }, { 0, 4 },  { 4, 0 },  { 1, 4 },  { -1, 4 }, { 4, 1 },  { -4, 1 }, { 3, 3 },  { -3, 3 },
    { 2, 4 },  { -2, 4 }, { 4, 2 },  { -4, 2 }, { 0, 5 },  { 3, 4 },  { -3, 4 }, { 4, 3 },  { -4, 3 }, { 5, 0 },
    { 1, 5 },  { -1, 5 }, { 5, 1 },  { -5, 1 }, { 2, 5 },  { -2, 5 }, { 5, 2 },  { -5, 2 }, { 4, 4 },  { -4, 4 },
    { 3, 5 },  { -3, 5 }, { 5, 3 },  { -5, 3 }, { 0, 6 },  { 6, 0 },  { 1, 6 },  { -1, 6 }, { 6, 1 },  { -6, 1 },
    { 2, 6 },  { -2, 6 }, { 6, 2 },  { -6, 2 }, { 4, 5 },  { -4, 5 }, { 5, 4 },  { -5, 4 }, { 3, 6 },  { -3, 6 },
    { 6, 3 },  { -6, 3 }, { 0, 7 },  { 7, 0 },  { 1, 7 },  { -1, 7 }, { 5, 5 },  { -5, 5 }, { 7, 1 },  { -7, 1 },
    { 4, 6 },  { -4, 6 }, { 6, 4 },  { -6, 4 }, { 2, 7 },  { -2, 7 }, { 7, 2 },  { -7, 2 }, { 3, 7 },  { -3, 7 },
    { 7, 3 },  { -7, 3 }, { 5, 6 },  { -5, 6 }, { 6, 5 },  { -6, 5 }, { 8, 0 },  { 4, 7 },  { -4, 7 }, { 7, 4 },
    { -7, 4 }, { 8, 1 },  { 8, 2 },  { 6, 6 },  { -6, 6 }, { 8, 3 },  { 5, 7 },  { -5, 7 }, { 7, 5 },  { -7, 5 },
    { 8, 4 },  { 6, 7 },  { -6, 7 }, { 7, 6 },  { -7, 6 }, { 8, 5 },  { 7, 7 },  { -7, 7 }, { 8, 6 },  { 8, 7 },
};

static int prefix_value(BitR* b, int code) {
    if (code < 4) return code + 1;
    int extra = (code - 2) >> 1, off = (2 + (code & 1)) << extra;
    return off + (int)br_read(b, extra) + 1;
}

static bool decode_stream(BitR* b, int w, int h, bool level0, uint32_t** out);

// The entropy-coded pixels of an image of w x h (ARGB).
static bool decode_pixels(BitR* b, int w, int h, bool level0, uint32_t* px) {
    int cache_bits = 0;
    if (br_read(b, 1)) {
        cache_bits = (int)br_read(b, 4);
        if (cache_bits < 1 || cache_bits > 11) return false;
    }
    uint32_t* meta = NULL;
    int meta_bits = 0, mw = 0, ngroups = 1;
    if (level0 && br_read(b, 1)) {
        meta_bits = (int)br_read(b, 3) + 2;
        mw = (w + (1 << meta_bits) - 1) >> meta_bits;
        int mh = (h + (1 << meta_bits) - 1) >> meta_bits;
        if (!decode_stream(b, mw, mh, false, &meta)) return false;
        for (int i = 0; i < mw * mh; i++) {
            int g = (int)((meta[i] >> 8) & 0xffff);
            if (g + 1 > ngroups) ngroups = g + 1;
        }
    }
    if (ngroups > 4096) {
        free(meta);
        return false;
    }
    Group* gr = calloc((size_t)ngroups, sizeof *gr);
    if (!gr) {
        free(meta);
        return false;
    }
    int csize = cache_bits ? 1 << cache_bits : 0;
    bool ok = true;
    for (int g = 0; g < ngroups && ok; g++) {
        int sizes[5] = { 256 + 24 + csize, 256, 256, 256, 40 };
        for (int k = 0; k < 5 && ok; k++) ok = read_code(b, sizes[k], &gr[g].h[k]);
    }
    uint32_t* cache = csize ? calloc((size_t)csize, sizeof(uint32_t)) : NULL;
    if (csize && !cache) ok = false;
    size_t total = (size_t)w * h, i = 0, cached = 0;
    while (ok && i < total) {
        if (b->eos) {
            ok = false;
            break;
        }
        const Group* G = &gr[meta ? (meta[((i / w) >> meta_bits) * mw + ((i % w) >> meta_bits)] >> 8) & 0xffff : 0];
        int s = huff_read(b, &G->h[0]);
        if (s < 0) {
            ok = false;
            break;
        }
        if (s < 256) {
            int r = huff_read(b, &G->h[1]), bl = huff_read(b, &G->h[2]), a = huff_read(b, &G->h[3]);
            if (r < 0 || bl < 0 || a < 0) {
                ok = false;
                break;
            }
            px[i++] = (uint32_t)a << 24 | (uint32_t)r << 16 | (uint32_t)s << 8 | (uint32_t)bl;
        } else if (s < 256 + 24) {
            int len = prefix_value(b, s - 256);
            int dc = huff_read(b, &G->h[4]);
            if (dc < 0) {
                ok = false;
                break;
            }
            int dcode = prefix_value(b, dc);
            long dist;
            if (dcode > 120) dist = dcode - 120;
            else {
                dist = DIST_MAP[dcode - 1][0] + (long)DIST_MAP[dcode - 1][1] * w;
                if (dist < 1) dist = 1;
            }
            if ((size_t)dist > i || i + (size_t)len > total) {
                ok = false;
                break;
            }
            for (int k = 0; k < len; k++, i++) px[i] = px[i - dist];
        } else {
            int ci = s - 280;
            if (!cache || ci >= csize) {
                ok = false;
                break;
            }
            // the cache holds every pixel up to the current one
            while (cached < i) {
                uint32_t v = px[cached++];
                cache[(0x1e35a7bdu * v) >> (32 - cache_bits)] = v;
            }
            px[i++] = cache[ci];
        }
        if (cache)
            while (cached < i) {
                uint32_t v = px[cached++];
                cache[(0x1e35a7bdu * v) >> (32 - cache_bits)] = v;
            }
    }
    for (int g = 0; g < ngroups; g++)
        for (int k = 0; k < 5; k++) huff_free(&gr[g].h[k]);
    free(gr);
    free(meta);
    free(cache);
    return ok;
}

static uint32_t avg2(uint32_t a, uint32_t b) { return (((a ^ b) & 0xfefefefeu) >> 1) + (a & b); }

static uint32_t clamp_add_sub_full(uint32_t a, uint32_t b, uint32_t c) {
    uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) {
        int v = (int)((a >> s) & 255) + (int)((b >> s) & 255) - (int)((c >> s) & 255);
        r |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << s;
    }
    return r;
}

static uint32_t clamp_add_sub_half(uint32_t a, uint32_t b) {
    uint32_t r = 0;
    for (int s = 0; s < 32; s += 8) {
        int x = (int)((a >> s) & 255), y = (int)((b >> s) & 255), v = x + (x - y) / 2;
        r |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << s;
    }
    return r;
}

static uint32_t select_px(uint32_t L, uint32_t T, uint32_t TL) {
    int pl = 0, pt = 0;
    for (int s = 0; s < 32; s += 8) {
        int l = (int)((L >> s) & 255), t = (int)((T >> s) & 255), tl = (int)((TL >> s) & 255), p = l + t - tl;
        pl += abs(p - l), pt += abs(p - t);
    }
    return pl < pt ? L : T;
}

static uint32_t add_px(uint32_t a, uint32_t b) {
    return (((a & 0xff00ff00u) + (b & 0xff00ff00u)) & 0xff00ff00u) | (((a & 0x00ff00ffu) + (b & 0x00ff00ffu)) & 0x00ff00ffu);
}

typedef struct Xform {
    int type, bits, xsize; // xsize: the width the transform sees
    uint32_t* data;
    int dw;
} Xform;

static bool decode_stream(BitR* b, int w, int h, bool level0, uint32_t** out) {
    Xform xf[4];
    int nx = 0, xsize = w;
    bool ok = true;
    if (level0) {
        unsigned seen = 0;
        while (ok && br_read(b, 1)) {
            int t = (int)br_read(b, 2);
            if ((seen >> t & 1) || nx == 4) {
                ok = false;
                break;
            }
            seen |= 1u << t;
            Xform* x = &xf[nx++];
            memset(x, 0, sizeof *x);
            x->type = t;
            x->xsize = xsize;
            if (t == 0 || t == 1) {
                x->bits = (int)br_read(b, 3) + 2;
                x->dw = (xsize + (1 << x->bits) - 1) >> x->bits;
                int dh = (h + (1 << x->bits) - 1) >> x->bits;
                ok = decode_stream(b, x->dw, dh, false, &x->data);
            } else if (t == 3) {
                int n = (int)br_read(b, 8) + 1;
                ok = decode_stream(b, n, 1, false, &x->data);
                if (ok) {
                    for (int i = 1; i < n; i++) x->data[i] = add_px(x->data[i], x->data[i - 1]);
                    uint32_t* pal = calloc(256, sizeof(uint32_t)); // indices past the table: transparent black
                    if (pal) memcpy(pal, x->data, sizeof(uint32_t) * (size_t)n);
                    free(x->data);
                    x->data = pal;
                    ok = pal != NULL;
                }
                x->bits = n > 16 ? 0 : n > 4 ? 1 : n > 2 ? 2 : 3;
                xsize = (xsize + (1 << x->bits) - 1) >> x->bits;
                x->dw = n;
            }
        }
    }
    uint32_t* px = ok ? malloc(sizeof(uint32_t) * (size_t)xsize * h + 4) : NULL;
    if (ok && px) ok = decode_pixels(b, xsize, h, level0, px);
    else ok = false;
    // the transforms backwards
    for (int k = nx - 1; ok && k >= 0; k--) {
        Xform* x = &xf[k];
        int W = x->xsize;
        if (x->type == 2) {
            for (size_t i = 0; i < (size_t)W * h; i++) {
                uint32_t p = px[i], g = (p >> 8) & 255;
                px[i] = (p & 0xff00ff00u) | ((((p >> 16) + g) & 255) << 16) | ((p + g) & 255);
            }
        } else if (x->type == 1) {
            for (int y = 0; y < h; y++)
                for (int xx = 0; xx < W; xx++) {
                    uint32_t m = x->data[(y >> x->bits) * x->dw + (xx >> x->bits)];
                    int8_t g2r = (int8_t)(m & 255), g2b = (int8_t)((m >> 8) & 255), r2b = (int8_t)((m >> 16) & 255);
                    uint32_t p = px[(size_t)y * W + xx];
                    int8_t g = (int8_t)((p >> 8) & 255);
                    int r = (int)((p >> 16) & 255) + ((g2r * g) >> 5);
                    r &= 255;
                    int bb = (int)(p & 255) + ((g2b * g) >> 5) + ((r2b * (int8_t)r) >> 5);
                    px[(size_t)y * W + xx] = (p & 0xff00ff00u) | (uint32_t)r << 16 | (uint32_t)(bb & 255);
                }
        } else if (x->type == 0) {
            for (int y = 0; y < h; y++)
                for (int xx = 0; xx < W; xx++) {
                    size_t i = (size_t)y * W + xx;
                    uint32_t pred;
                    if (y == 0) pred = xx == 0 ? 0xff000000u : px[i - 1];
                    else if (xx == 0) pred = px[i - W];
                    else {
                        int mode = (int)((x->data[(y >> x->bits) * x->dw + (xx >> x->bits)] >> 8) & 15);
                        uint32_t L = px[i - 1], T = px[i - W], TL = px[i - W - 1], TR = px[i - W + 1];
                        switch (mode) {
                        case 0: pred = 0xff000000u; break;
                        case 1: pred = L; break;
                        case 2: pred = T; break;
                        case 3: pred = TR; break;
                        case 4: pred = TL; break;
                        case 5: pred = avg2(avg2(L, TR), T); break;
                        case 6: pred = avg2(L, TL); break;
                        case 7: pred = avg2(L, T); break;
                        case 8: pred = avg2(TL, T); break;
                        case 9: pred = avg2(T, TR); break;
                        case 10: pred = avg2(avg2(L, TL), avg2(T, TR)); break;
                        case 11: pred = select_px(L, T, TL); break;
                        case 12: pred = clamp_add_sub_full(L, T, TL); break;
                        case 13: pred = clamp_add_sub_half(avg2(L, T), TL); break;
                        default: pred = 0; break;
                        }
                    }
                    px[i] = add_px(px[i], pred);
                }
        } else if (x->type == 3) {
            int nb = x->bits, per = 1 << nb, bpp = 8 >> nb, packed = (W + per - 1) >> nb;
            uint32_t* o = malloc(sizeof(uint32_t) * (size_t)W * h + 4);
            if (!o) {
                ok = false;
                break;
            }
            for (int y = 0; y < h; y++)
                for (int xx = 0; xx < W; xx++) {
                    uint32_t g = (px[(size_t)y * packed + (xx >> nb)] >> 8) & 255;
                    uint32_t idx = nb ? (g >> (bpp * (xx & (per - 1)))) & ((1u << bpp) - 1) : g;
                    o[(size_t)y * W + xx] = x->data[idx];
                }
            free(px);
            px = o;
        }
    }
    for (int k = 0; k < nx; k++) free(xf[k].data);
    if (!ok) {
        free(px);
        return false;
    }
    *out = px;
    return true;
}

// A VP8L image (with its 5-byte header) into ARGB pixels.
static uint32_t* vp8l_decode(const uint8_t* d, size_t n, int* w, int* h) {
    if (n < 5 || d[0] != 0x2f) return NULL;
    BitR b;
    br_init(&b, d + 1, n - 1);
    *w = (int)br_read(&b, 14) + 1;
    *h = (int)br_read(&b, 14) + 1;
    br_read(&b, 1); // alpha is used (a hint)
    if (br_read(&b, 3) != 0) return NULL;
    uint32_t* px = NULL;
    if (!decode_stream(&b, *w, *h, true, &px)) return NULL;
    return px;
}

// ===========================================================================
// VP8
// ===========================================================================

typedef struct BoolD {
    const uint8_t *p, *end;
    uint32_t value, range;
    int bit_count;
} BoolD;

static void bd_init(BoolD* d, const uint8_t* p, size_t n) {
    d->p = p, d->end = p + n;
    d->value = 0;
    for (int i = 0; i < 2; i++) d->value = d->value << 8 | (d->p < d->end ? *d->p++ : 0);
    d->range = 255;
    d->bit_count = 0;
}

static int bd_bool(BoolD* d, int prob) {
    uint32_t split = 1 + (((d->range - 1) * (uint32_t)prob) >> 8), big = split << 8;
    int r;
    if (d->value >= big) {
        r = 1;
        d->range -= split;
        d->value -= big;
    } else {
        r = 0;
        d->range = split;
    }
    while (d->range < 128) {
        d->value <<= 1;
        d->range <<= 1;
        if (++d->bit_count == 8) {
            d->bit_count = 0;
            if (d->p < d->end) d->value |= *d->p++;
        }
    }
    return r;
}

static int bd_lit(BoolD* d, int n) {
    int v = 0;
    while (n--) v = v << 1 | bd_bool(d, 128);
    return v;
}

static int bd_signed(BoolD* d, int n) {
    int v = bd_lit(d, n);
    return bd_bool(d, 128) ? -v : v;
}

static int bd_tree(BoolD* d, const int8_t* t, const uint8_t* p) {
    int i = 0;
    while ((i = t[i + bd_bool(d, p[i >> 1])]) > 0) {}
    return -i;
}

enum { DC_PRED = 0, V_PRED, H_PRED, TM_PRED, B_PRED };
enum { B_DC = 0, B_TM, B_VE, B_HE, B_LD, B_RD, B_VR, B_VL, B_HD, B_HU };

static const int8_t YMODE_TREE[8] = { -B_PRED, 2, 4, 6, -DC_PRED, -V_PRED, -H_PRED, -TM_PRED };
static const uint8_t YMODE_PROB[4] = { 145, 156, 163, 128 };
static const int8_t UVMODE_TREE[6] = { -DC_PRED, 2, -V_PRED, 4, -H_PRED, -TM_PRED };
static const uint8_t UVMODE_PROB[3] = { 142, 114, 183 };
static const int8_t BMODE_TREE[18] = { -B_DC, 2, -B_TM, 4, -B_VE, 6, 8, 12, -B_HE, 10, -B_RD, -B_VR, -B_LD, 14, -B_VL, 16, -B_HD, -B_HU };
static const int8_t SEG_TREE[6] = { 2, 4, -0, -1, -2, -3 };
static const uint8_t BANDS[17] = { 0, 1, 2, 3, 6, 4, 5, 6, 6, 6, 6, 6, 6, 6, 6, 7, 0 };
static const uint8_t ZZ[16] = { 0, 1, 4, 8, 5, 2, 3, 6, 9, 12, 13, 10, 7, 11, 14, 15 };
static const uint8_t CAT3[] = { 173, 148, 140 }, CAT4[] = { 176, 155, 140, 135 }, CAT5[] = { 180, 157, 141, 134, 130 };
static const uint8_t CAT6[] = { 254, 254, 243, 230, 196, 177, 153, 140, 133, 130, 129 };

typedef struct Vp8 {
    int w, h, mbw, mbh;
    uint8_t probs[4][8][3][11];
    // per segment: dequant (y dc, y ac, y2 dc, y2 ac, uv dc, uv ac), loop filter level
    int dq[4][6];
    int seg_lf[4];
    bool seg_on, seg_map, seg_abs;
    uint8_t seg_prob[3];
    int filter_type, level, sharp;
    bool lf_delta;
    int ref_delta[4], mode_delta[4];
    bool skip_on;
    int skip_prob;
    uint8_t *Y, *U, *V; // MB-aligned planes
    int ys, uvs;        // strides
} Vp8;

static int get_coeffs(BoolD* d, const uint8_t (*p)[3][11], int ctx, int first, const int dq[2], int16_t out[16]) {
    int n = first;
    const uint8_t* pr = p[BANDS[n]][ctx];
    if (!bd_bool(d, pr[0])) return first;
    while (n < 16) {
        while (!bd_bool(d, pr[1])) { // DCT_0
            pr = p[BANDS[++n]][0];
            if (n == 16) return 16;
        }
        int v;
        const uint8_t* nx;
        if (!bd_bool(d, pr[2])) {
            v = 1;
            nx = p[BANDS[n + 1]][1];
        } else {
            if (!bd_bool(d, pr[3])) {
                if (!bd_bool(d, pr[4])) v = 2;
                else v = 3 + bd_bool(d, pr[5]);
            } else if (!bd_bool(d, pr[6])) {
                if (!bd_bool(d, pr[7])) v = 5 + bd_bool(d, 159);
                else {
                    v = 7 + 2 * bd_bool(d, 165);
                    v += bd_bool(d, 145);
                }
            } else {
                int b1 = bd_bool(d, pr[8]), b0 = bd_bool(d, pr[9 + b1]), cat = 2 * b1 + b0;
                const uint8_t* t = cat == 0 ? CAT3 : cat == 1 ? CAT4 : cat == 2 ? CAT5 : CAT6;
                int nb = cat == 0 ? 3 : cat == 1 ? 4 : cat == 2 ? 5 : 11, e = 0;
                for (int k = 0; k < nb; k++) e = e * 2 + bd_bool(d, t[k]);
                v = (cat == 0 ? 11 : cat == 1 ? 19 : cat == 2 ? 35 : 67) + e;
            }
            nx = p[BANDS[n + 1]][2];
        }
        if (bd_bool(d, 128)) v = -v;
        out[ZZ[n]] = (int16_t)(v * dq[n > 0 ? 1 : 0]);
        n++;
        if (n == 16 || !bd_bool(d, nx[0])) return n;
        pr = nx;
    }
    return 16;
}

static void iwht(const int16_t in[16], int16_t out[16]) {
    int t[16];
    for (int i = 0; i < 4; i++) {
        int a1 = in[i] + in[12 + i], b1 = in[4 + i] + in[8 + i], c1 = in[4 + i] - in[8 + i], d1 = in[i] - in[12 + i];
        t[i] = a1 + b1, t[4 + i] = c1 + d1, t[8 + i] = a1 - b1, t[12 + i] = d1 - c1;
    }
    for (int i = 0; i < 4; i++) {
        int a1 = t[4 * i] + t[4 * i + 3], b1 = t[4 * i + 1] + t[4 * i + 2], c1 = t[4 * i + 1] - t[4 * i + 2],
            d1 = t[4 * i] - t[4 * i + 3];
        out[4 * i] = (int16_t)((a1 + b1 + 3) >> 3), out[4 * i + 1] = (int16_t)((c1 + d1 + 3) >> 3);
        out[4 * i + 2] = (int16_t)((a1 - b1 + 3) >> 3), out[4 * i + 3] = (int16_t)((d1 - c1 + 3) >> 3);
    }
}

static uint8_t clip8(int v) { return (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v); }

// The 4 x 4 inverse DCT added to dst (stride).
static void idct_add(const int16_t in[16], uint8_t* dst, int stride) {
    int t[16];
    for (int i = 0; i < 4; i++) {
        int a1 = in[i] + in[8 + i], b1 = in[i] - in[8 + i];
        int c1 = ((in[4 + i] * 35468) >> 16) - (in[12 + i] + ((in[12 + i] * 20091) >> 16));
        int d1 = (in[4 + i] + ((in[4 + i] * 20091) >> 16)) + ((in[12 + i] * 35468) >> 16);
        t[i] = a1 + d1, t[12 + i] = a1 - d1, t[4 + i] = b1 + c1, t[8 + i] = b1 - c1;
    }
    for (int i = 0; i < 4; i++) {
        const int* r = t + 4 * i;
        int a1 = r[0] + r[2], b1 = r[0] - r[2];
        int c1 = ((r[1] * 35468) >> 16) - (r[3] + ((r[3] * 20091) >> 16));
        int d1 = (r[1] + ((r[1] * 20091) >> 16)) + ((r[3] * 35468) >> 16);
        uint8_t* o = dst + stride * i;
        o[0] = clip8(o[0] + ((a1 + d1 + 4) >> 3));
        o[3] = clip8(o[3] + ((a1 - d1 + 4) >> 3));
        o[1] = clip8(o[1] + ((b1 + c1 + 4) >> 3));
        o[2] = clip8(o[2] + ((b1 - c1 + 4) >> 3));
    }
}

// 16 x 16 or 8 x 8 whole block prediction (DC, V, H, TM) at dst; the edges come from the plane (127 above the top, 129
// left of the left column, as the specification's borders).
static void predict_block(uint8_t* dst, int stride, int size, int mode, bool top, bool left) {
    uint8_t A[16], L[16], P;
    for (int i = 0; i < size; i++) {
        A[i] = top ? 127 : dst[i - stride];
        L[i] = left ? 129 : dst[i * stride - 1];
    }
    P = top ? 127 : left ? 129 : dst[-stride - 1];
    int shf = size == 16 ? 4 : 3;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            int v;
            switch (mode) {
            case V_PRED: v = A[x]; break;
            case H_PRED: v = L[y]; break;
            case TM_PRED: v = L[y] + A[x] - P; break;
            default: {
                int s = 0;
                if (!top && !left) {
                    for (int i = 0; i < size; i++) s += A[i] + L[i];
                    v = (s + (1 << shf)) >> (shf + 1);
                } else if (!top) {
                    for (int i = 0; i < size; i++) s += A[i];
                    v = (s + (1 << (shf - 1))) >> shf;
                } else if (!left) {
                    for (int i = 0; i < size; i++) s += L[i];
                    v = (s + (1 << (shf - 1))) >> shf;
                } else v = 128;
            }
            }
            dst[y * stride + x] = clip8(v);
        }
}

static uint8_t avg3(int x, int y, int z) { return (uint8_t)((x + y + y + z + 2) >> 2); }
static uint8_t avg2p(int x, int y) { return (uint8_t)((x + y + 1) >> 1); }

// One 4 x 4 subblock (B_PRED): A[-1..7] above (with the corner), L[0..3] left.
static void predict_sub(uint8_t* dst, int stride, int mode, const uint8_t* A, const uint8_t* L) {
    uint8_t B[4][4], E[9];
    E[0] = L[3], E[1] = L[2], E[2] = L[1], E[3] = L[0], E[4] = A[-1];
    E[5] = A[0], E[6] = A[1], E[7] = A[2], E[8] = A[3];
#define AV3(p) avg3((p)[-1], (p)[0], (p)[1])
#define AV2(p) avg2p((p)[0], (p)[1])
    switch (mode) {
    case B_DC: {
        int v = 4;
        for (int i = 0; i < 4; i++) v += A[i] + L[i];
        v >>= 3;
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) B[r][c] = (uint8_t)v;
    } break;
    case B_TM:
        for (int r = 0; r < 4; r++)
            for (int c = 0; c < 4; c++) B[r][c] = clip8(L[r] + A[c] - A[-1]);
        break;
    case B_VE:
        for (int c = 0; c < 4; c++) B[0][c] = B[1][c] = B[2][c] = B[3][c] = AV3(A + c);
        break;
    case B_HE: {
        uint8_t Lm[5] = { A[-1], L[0], L[1], L[2], L[3] };
        B[3][0] = B[3][1] = B[3][2] = B[3][3] = avg3(L[2], L[3], L[3]);
        for (int r = 2; r >= 0; r--) {
            uint8_t v = avg3(Lm[r], Lm[r + 1], Lm[r + 2]);
            B[r][0] = B[r][1] = B[r][2] = B[r][3] = v;
        }
    } break;
    case B_LD:
        B[0][0] = AV3(A + 1);
        B[0][1] = B[1][0] = AV3(A + 2);
        B[0][2] = B[1][1] = B[2][0] = AV3(A + 3);
        B[0][3] = B[1][2] = B[2][1] = B[3][0] = AV3(A + 4);
        B[1][3] = B[2][2] = B[3][1] = AV3(A + 5);
        B[2][3] = B[3][2] = AV3(A + 6);
        B[3][3] = avg3(A[6], A[7], A[7]);
        break;
    case B_RD:
        B[3][0] = AV3(E + 1);
        B[3][1] = B[2][0] = AV3(E + 2);
        B[3][2] = B[2][1] = B[1][0] = AV3(E + 3);
        B[3][3] = B[2][2] = B[1][1] = B[0][0] = AV3(E + 4);
        B[2][3] = B[1][2] = B[0][1] = AV3(E + 5);
        B[1][3] = B[0][2] = AV3(E + 6);
        B[0][3] = AV3(E + 7);
        break;
    case B_VR:
        B[3][0] = AV3(E + 2);
        B[2][0] = AV3(E + 3);
        B[3][1] = B[1][0] = AV3(E + 4);
        B[2][1] = B[0][0] = AV2(E + 4);
        B[3][2] = B[1][1] = AV3(E + 5);
        B[2][2] = B[0][1] = AV2(E + 5);
        B[3][3] = B[1][2] = AV3(E + 6);
        B[2][3] = B[0][2] = AV2(E + 6);
        B[1][3] = AV3(E + 7);
        B[0][3] = AV2(E + 7);
        break;
    case B_VL:
        B[0][0] = AV2(A);
        B[1][0] = AV3(A + 1);
        B[2][0] = B[0][1] = AV2(A + 1);
        B[1][1] = B[3][0] = AV3(A + 2);
        B[2][1] = B[0][2] = AV2(A + 2);
        B[3][1] = B[1][2] = AV3(A + 3);
        B[2][2] = B[0][3] = AV2(A + 3);
        B[3][2] = B[1][3] = AV3(A + 4);
        B[2][3] = AV3(A + 5);
        B[3][3] = AV3(A + 6);
        break;
    case B_HD:
        B[3][0] = AV2(E);
        B[3][1] = AV3(E + 1);
        B[2][0] = B[3][2] = AV2(E + 1);
        B[2][1] = B[3][3] = AV3(E + 2);
        B[2][2] = B[1][0] = AV2(E + 2);
        B[2][3] = B[1][1] = AV3(E + 3);
        B[1][2] = B[0][0] = AV2(E + 3);
        B[1][3] = B[0][1] = AV3(E + 4);
        B[0][2] = AV3(E + 5);
        B[0][3] = AV3(E + 6);
        break;
    default: // B_HU
        B[0][0] = AV2(L);
        B[0][1] = AV3(L + 1);
        B[0][2] = B[1][0] = AV2(L + 1);
        B[0][3] = B[1][1] = AV3(L + 2);
        B[1][2] = B[2][0] = AV2(L + 2);
        B[1][3] = B[2][1] = avg3(L[2], L[3], L[3]);
        B[2][2] = B[2][3] = B[3][0] = B[3][1] = B[3][2] = B[3][3] = L[3];
        break;
    }
#undef AV3
#undef AV2
    for (int r = 0; r < 4; r++) memcpy(dst + r * stride, B[r], 4);
}

// --- Loop filters ---

static int s8(int v) { return v < -128 ? -128 : v > 127 ? 127 : v; }
static int u2s(int v) { return v - 128; }
static uint8_t s2u(int v) { return (uint8_t)(s8(v) + 128); }

static int common_adjust(bool outer, uint8_t* P1, uint8_t* P0, uint8_t* Q0, uint8_t* Q1) {
    int p1 = u2s(*P1), p0 = u2s(*P0), q0 = u2s(*Q0), q1 = u2s(*Q1);
    int a = s8((outer ? s8(p1 - q1) : 0) + 3 * (q0 - p0));
    int b = s8(a + 3) >> 3;
    a = s8(a + 4) >> 3;
    *Q0 = s2u(q0 - a);
    *P0 = s2u(p0 + b);
    return a;
}

static bool filter_yes(int I, int E, int p3, int p2, int p1, int p0, int q0, int q1, int q2, int q3) {
    return (abs(p0 - q0) * 2 + abs(p1 - q1) / 2) <= E && abs(p3 - p2) <= I && abs(p2 - p1) <= I && abs(p1 - p0) <= I &&
           abs(q3 - q2) <= I && abs(q2 - q1) <= I && abs(q1 - q0) <= I;
}

// One segment across an edge at p (step: between the pixels of the segment).
static void filter_seg(uint8_t* p, int step, int kind, int hev_t, int I, int E) {
    uint8_t *P3 = p - 4 * step, *P2 = p - 3 * step, *P1 = p - 2 * step, *P0 = p - step;
    uint8_t *Q0 = p, *Q1 = p + step, *Q2 = p + 2 * step, *Q3 = p + 3 * step;
    if (kind == 0) { // simple
        if (abs(*P0 - *Q0) * 2 + abs(*P1 - *Q1) / 2 <= E) common_adjust(true, P1, P0, Q0, Q1);
        return;
    }
    int p3 = u2s(*P3), p2 = u2s(*P2), p1 = u2s(*P1), p0 = u2s(*P0), q0 = u2s(*Q0), q1 = u2s(*Q1), q2 = u2s(*Q2), q3 = u2s(*Q3);
    if (!filter_yes(I, E, q3, q2, q1, q0, p0, p1, p2, p3)) return;
    bool hv = abs(p1 - p0) > hev_t || abs(q1 - q0) > hev_t;
    if (kind == 1) { // subblock edge
        int a = (common_adjust(hv, P1, P0, Q0, Q1) + 1) >> 1;
        if (!hv) {
            *Q1 = s2u(q1 - a);
            *P1 = s2u(p1 + a);
        }
    } else { // macroblock edge
        if (!hv) {
            int w = s8(s8(p1 - q1) + 3 * (q0 - p0));
            int a = s8((27 * w + 63) >> 7);
            *Q0 = s2u(q0 - a), *P0 = s2u(p0 + a);
            a = s8((18 * w + 63) >> 7);
            *Q1 = s2u(q1 - a), *P1 = s2u(p1 + a);
            a = s8((9 * w + 63) >> 7);
            *Q2 = s2u(q2 - a), *P2 = s2u(p2 + a);
        } else {
            common_adjust(true, P1, P0, Q0, Q1);
        }
    }
}

static void filter_edge(uint8_t* p, int along, int across, int len, int kind, int hev_t, int I, int E) {
    for (int i = 0; i < len; i++) filter_seg(p + along * i, across, kind, hev_t, I, E);
}

typedef struct MbInfo {
    uint8_t ymode, seg;
    bool coeffs; // some coefficient (the inner edges are filtered)
} MbInfo;

static uint8_t* vp8_decode(const uint8_t* d, size_t n, int* ow, int* oh, char* err, size_t cap) {
    if (n < 10) return NULL;
    uint32_t tag = (uint32_t)d[0] | (uint32_t)d[1] << 8 | (uint32_t)d[2] << 16;
    bool key = !(tag & 1);
    size_t part0 = tag >> 5;
    if (!key || d[3] != 0x9d || d[4] != 0x01 || d[5] != 0x2a) {
        imgr_err(err, cap, N_("WebP com quadro VP8 inválido."));
        return NULL;
    }
    Vp8* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->w = (d[6] | d[7] << 8) & 0x3fff;
    v->h = (d[8] | d[9] << 8) & 0x3fff;
    v->mbw = (v->w + 15) / 16, v->mbh = (v->h + 15) / 16;
    const uint8_t* p = d + 10;
    size_t rem = n - 10;
    if (part0 > rem) part0 = rem;
    BoolD bd;
    bd_init(&bd, p, part0);
    bd_lit(&bd, 1); // color space
    bd_lit(&bd, 1); // clamping (pixels are always clamped here)
    v->seg_on = bd_lit(&bd, 1);
    int seg_q[4] = { 0 }, seg_l[4] = { 0 };
    for (int i = 0; i < 3; i++) v->seg_prob[i] = 255;
    if (v->seg_on) {
        v->seg_map = bd_lit(&bd, 1);
        bool upd = bd_lit(&bd, 1);
        if (upd) {
            v->seg_abs = bd_lit(&bd, 1);
            for (int i = 0; i < 4; i++) seg_q[i] = bd_lit(&bd, 1) ? bd_signed(&bd, 7) : 0;
            for (int i = 0; i < 4; i++) seg_l[i] = bd_lit(&bd, 1) ? bd_signed(&bd, 6) : 0;
        }
        if (v->seg_map)
            for (int i = 0; i < 3; i++) v->seg_prob[i] = (uint8_t)(bd_lit(&bd, 1) ? bd_lit(&bd, 8) : 255);
    }
    v->filter_type = bd_lit(&bd, 1);
    v->level = bd_lit(&bd, 6);
    v->sharp = bd_lit(&bd, 3);
    v->lf_delta = bd_lit(&bd, 1);
    if (v->lf_delta && bd_lit(&bd, 1)) {
        for (int i = 0; i < 4; i++)
            if (bd_lit(&bd, 1)) v->ref_delta[i] = bd_signed(&bd, 6);
        for (int i = 0; i < 4; i++)
            if (bd_lit(&bd, 1)) v->mode_delta[i] = bd_signed(&bd, 6);
    }
    int nparts = 1 << bd_lit(&bd, 2);
    int yac = bd_lit(&bd, 7);
    int dlt[5];
    for (int i = 0; i < 5; i++) dlt[i] = bd_lit(&bd, 1) ? bd_signed(&bd, 4) : 0; // y dc, y2 dc, y2 ac, uv dc, uv ac
    for (int s = 0; s < 4; s++) {
        int q = v->seg_on ? (v->seg_abs ? seg_q[s] : yac + seg_q[s]) : yac;
#define QI(x) ((x) < 0 ? 0 : (x) > 127 ? 127 : (x))
        v->dq[s][0] = VP8_DC_Q[QI(q + dlt[0])];
        v->dq[s][1] = VP8_AC_Q[QI(q)];
        v->dq[s][2] = VP8_DC_Q[QI(q + dlt[1])] * 2;
        v->dq[s][3] = VP8_AC_Q[QI(q + dlt[2])] * 155 / 100;
        if (v->dq[s][3] < 8) v->dq[s][3] = 8;
        v->dq[s][4] = VP8_DC_Q[QI(q + dlt[3])];
        if (v->dq[s][4] > 132) v->dq[s][4] = 132;
        v->dq[s][5] = VP8_AC_Q[QI(q + dlt[4])];
#undef QI
        int lf = v->seg_on ? (v->seg_abs ? seg_l[s] : v->level + seg_l[s]) : v->level;
        v->seg_lf[s] = lf < 0 ? 0 : lf > 63 ? 63 : lf;
    }
    bd_lit(&bd, 1); // refresh entropy probs
    memcpy(v->probs, VP8_COEF_DEFAULT, sizeof v->probs);
    for (int i = 0; i < 4; i++)
        for (int j = 0; j < 8; j++)
            for (int k = 0; k < 3; k++)
                for (int l = 0; l < 11; l++)
                    if (bd_bool(&bd, VP8_COEF_UPDATE[i][j][k][l])) v->probs[i][j][k][l] = (uint8_t)bd_lit(&bd, 8);
    v->skip_on = bd_lit(&bd, 1);
    if (v->skip_on) v->skip_prob = bd_lit(&bd, 8);
    // the coefficient partitions
    const uint8_t* pp = p + part0;
    size_t prem = rem - part0;
    if ((size_t)(nparts - 1) * 3 > prem) {
        free(v);
        return NULL;
    }
    BoolD parts[8];
    const uint8_t* pdata = pp + (nparts - 1) * 3;
    size_t left = prem - (size_t)(nparts - 1) * 3;
    for (int i = 0; i < nparts; i++) {
        size_t sz = i < nparts - 1 ? (size_t)(pp[i * 3] | pp[i * 3 + 1] << 8 | pp[i * 3 + 2] << 16) : left;
        if (sz > left) sz = left;
        bd_init(&parts[i], pdata, sz);
        pdata += sz;
        left -= sz;
    }
    v->ys = v->mbw * 16, v->uvs = v->mbw * 8;
    v->Y = malloc((size_t)v->ys * v->mbh * 16);
    v->U = malloc((size_t)v->uvs * v->mbh * 8);
    v->V = malloc((size_t)v->uvs * v->mbh * 8);
    MbInfo* info = calloc((size_t)v->mbw * v->mbh, sizeof *info);
    uint8_t* above_b = malloc((size_t)v->mbw * 4); // the subblock modes of the row above (bottom row of each MB)
    uint8_t* above_nz = calloc((size_t)v->mbw, 9); // 4 Y, 2 U, 2 V, Y2
    if (!v->Y || !v->U || !v->V || !info || !above_b || !above_nz) {
        free(v->Y), free(v->U), free(v->V), free(info), free(above_b), free(above_nz), free(v);
        return NULL;
    }
    memset(above_b, B_DC, (size_t)v->mbw * 4);
    for (int my = 0; my < v->mbh; my++) {
        BoolD* td = &parts[my & (nparts - 1)];
        uint8_t left_b[4] = { B_DC, B_DC, B_DC, B_DC }, left_nz[9] = { 0 };
        for (int mx = 0; mx < v->mbw; mx++) {
            MbInfo* mi = &info[my * v->mbw + mx];
            int seg = 0;
            if (v->seg_map) seg = bd_tree(&bd, SEG_TREE, v->seg_prob);
            bool skip = v->skip_on ? bd_bool(&bd, v->skip_prob) : false;
            int ymode = bd_tree(&bd, YMODE_TREE, YMODE_PROB);
            uint8_t bmodes[16];
            uint8_t* ab = above_b + mx * 4;
            if (ymode == B_PRED) {
                for (int i = 0; i < 16; i++) {
                    int A = i < 4 ? ab[i] : bmodes[i - 4], L = (i & 3) ? bmodes[i - 1] : left_b[i >> 2];
                    bmodes[i] = (uint8_t)bd_tree(&bd, BMODE_TREE, VP8_KF_BMODE[A][L]);
                }
            } else {
                int b = ymode == DC_PRED ? B_DC : ymode == V_PRED ? B_VE : ymode == H_PRED ? B_HE : B_TM;
                memset(bmodes, b, 16);
            }
            for (int i = 0; i < 4; i++) ab[i] = bmodes[12 + i], left_b[i] = bmodes[i * 4 + 3];
            int uvmode = bd_tree(&bd, UVMODE_TREE, UVMODE_PROB);
            // the residue
            int16_t coef[25][16];
            memset(coef, 0, sizeof coef);
            const int* dq = v->dq[seg];
            uint8_t* anz = above_nz + mx * 9;
            bool any = false;
            int nzmask[25] = { 0 };
            if (!skip) {
                int first = 0;
                if (ymode != B_PRED) {
                    int dqy2[2] = { dq[2], dq[3] };
                    int16_t y2[16] = { 0 };
                    int nz = get_coeffs(td, (const uint8_t(*)[3][11])v->probs[1], anz[8] + left_nz[8], 0, dqy2, y2);
                    anz[8] = left_nz[8] = nz > 0;
                    int16_t dc[16];
                    iwht(y2, dc);
                    for (int i = 0; i < 16; i++) coef[i][0] = dc[i];
                    first = 1;
                }
                int dqy[2] = { dq[0], dq[1] }, dquv[2] = { dq[4], dq[5] };
                int type = ymode != B_PRED ? 0 : 3;
                for (int i = 0; i < 16; i++) {
                    int bx = i & 3, by = i >> 2;
                    int nz = get_coeffs(td, (const uint8_t(*)[3][11])v->probs[type], anz[bx] + left_nz[by], first, dqy, coef[i]);
                    anz[bx] = left_nz[by] = nz > first;
                    nzmask[i] = nz > first;
                }
                for (int c = 0; c < 2; c++)
                    for (int i = 0; i < 4; i++) {
                        int bx = i & 1, by = i >> 1;
                        int nz = get_coeffs(td, (const uint8_t(*)[3][11])v->probs[2], anz[4 + c * 2 + bx] + left_nz[4 + c * 2 + by],
                                            0, dquv, coef[16 + c * 4 + i]);
                        anz[4 + c * 2 + bx] = left_nz[4 + c * 2 + by] = nz > 0;
                        nzmask[16 + c * 4 + i] = nz > 0;
                    }
                for (int i = 0; i < 24 && !any; i++)
                    for (int k = 0; k < 16 && !any; k++) any = coef[i][k] != 0;
            } else {
                for (int k = 0; k < 8; k++) anz[k] = left_nz[k] = 0;
                if (ymode != B_PRED) anz[8] = left_nz[8] = 0;
            }
            (void)nzmask;
            mi->ymode = (uint8_t)ymode, mi->seg = (uint8_t)seg, mi->coeffs = any;
            // reconstruction
            uint8_t* ydst = v->Y + (size_t)my * 16 * v->ys + mx * 16;
            bool top = my == 0, lft = mx == 0;
            if (ymode == B_PRED) {
                for (int i = 0; i < 16; i++) {
                    int bx = i & 3, by = i >> 2;
                    uint8_t* sb = ydst + by * 4 * v->ys + bx * 4;
                    uint8_t Ab[9], L[4];
                    uint8_t* A = Ab + 1;
                    bool at_top = top && by == 0, at_left = lft && bx == 0;
                    for (int k = 0; k < 4; k++) {
                        A[k] = at_top ? 127 : sb[k - v->ys];
                        L[k] = at_left ? 129 : sb[k * v->ys - 1];
                    }
                    A[-1] = at_top ? 127 : at_left ? 129 : sb[-v->ys - 1];
                    // above-right: inside the macroblock, the decoded row above; the right column (subblocks 3, 7,
                    // 11, 15) uses (-1, 16..19) of the macroblock (the last pixel repeated on the rightmost one)
                    for (int k = 4; k < 8; k++) {
                        if (bx < 3) A[k] = at_top ? 127 : sb[k - v->ys];
                        else if (top) A[k] = 127;
                        else {
                            const uint8_t* row = ydst - v->ys;
                            A[k] = mx == v->mbw - 1 ? row[15] : row[16 + k - 4];
                        }
                    }
                    predict_sub(sb, v->ys, bmodes[i], A, L);
                    idct_add(coef[i], sb, v->ys);
                }
            } else {
                predict_block(ydst, v->ys, 16, ymode, top, lft);
                for (int i = 0; i < 16; i++) idct_add(coef[i], ydst + (i >> 2) * 4 * v->ys + (i & 3) * 4, v->ys);
            }
            for (int c = 0; c < 2; c++) {
                uint8_t* pl = c ? v->V : v->U;
                uint8_t* cd = pl + (size_t)my * 8 * v->uvs + mx * 8;
                predict_block(cd, v->uvs, 8, uvmode, top, lft);
                for (int i = 0; i < 4; i++) idct_add(coef[16 + c * 4 + i], cd + (i >> 1) * 4 * v->uvs + (i & 1) * 4, v->uvs);
            }
        }
    }
    // the loop filter over the reconstructed frame
    if (v->level > 0)
        for (int my = 0; my < v->mbh; my++)
            for (int mx = 0; mx < v->mbw; mx++) {
                const MbInfo* mi = &info[my * v->mbw + mx];
                int lvl = v->seg_lf[mi->seg];
                if (v->lf_delta) {
                    lvl += v->ref_delta[0];
                    if (mi->ymode == B_PRED) lvl += v->mode_delta[0];
                }
                lvl = lvl < 0 ? 0 : lvl > 63 ? 63 : lvl;
                if (!lvl) continue;
                int I = lvl;
                if (v->sharp) {
                    I >>= v->sharp > 4 ? 2 : 1;
                    if (I > 9 - v->sharp) I = 9 - v->sharp;
                }
                if (I < 1) I = 1;
                int hev_t = lvl >= 40 ? 2 : lvl >= 15 ? 1 : 0;
                int mbE = (lvl + 2) * 2 + I, subE = lvl * 2 + I;
                bool inner = mi->ymode == B_PRED || mi->coeffs;
                uint8_t* y = v->Y + (size_t)my * 16 * v->ys + mx * 16;
                uint8_t* u = v->U + (size_t)my * 8 * v->uvs + mx * 8;
                uint8_t* vv = v->V + (size_t)my * 8 * v->uvs + mx * 8;
                if (v->filter_type == 1) { // simple: luma only
                    if (mx > 0) filter_edge(y, v->ys, 1, 16, 0, 0, I, mbE);
                    if (inner)
                        for (int k = 4; k < 16; k += 4) filter_edge(y + k, v->ys, 1, 16, 0, 0, I, subE);
                    if (my > 0) filter_edge(y, 1, v->ys, 16, 0, 0, I, mbE);
                    if (inner)
                        for (int k = 4; k < 16; k += 4) filter_edge(y + k * v->ys, 1, v->ys, 16, 0, 0, I, subE);
                    continue;
                }
                if (mx > 0) {
                    filter_edge(y, v->ys, 1, 16, 2, hev_t, I, mbE);
                    filter_edge(u, v->uvs, 1, 8, 2, hev_t, I, mbE);
                    filter_edge(vv, v->uvs, 1, 8, 2, hev_t, I, mbE);
                }
                if (inner) {
                    for (int k = 4; k < 16; k += 4) filter_edge(y + k, v->ys, 1, 16, 1, hev_t, I, subE);
                    filter_edge(u + 4, v->uvs, 1, 8, 1, hev_t, I, subE);
                    filter_edge(vv + 4, v->uvs, 1, 8, 1, hev_t, I, subE);
                }
                if (my > 0) {
                    filter_edge(y, 1, v->ys, 16, 2, hev_t, I, mbE);
                    filter_edge(u, 1, v->uvs, 8, 2, hev_t, I, mbE);
                    filter_edge(vv, 1, v->uvs, 8, 2, hev_t, I, mbE);
                }
                if (inner) {
                    for (int k = 4; k < 16; k += 4) filter_edge(y + k * v->ys, 1, v->ys, 16, 1, hev_t, I, subE);
                    filter_edge(u + 4 * v->uvs, 1, v->uvs, 8, 1, hev_t, I, subE);
                    filter_edge(vv + 4 * v->uvs, 1, v->uvs, 8, 1, hev_t, I, subE);
                }
            }
    // YUV to RGB, libwebp's fixed point with "fancy" chroma upsampling
    int W = v->w, H = v->h;
    uint8_t* rgba = malloc((size_t)W * H * 4 + 4);
    if (rgba) {
#define MHI(x, c) (((x) * (c)) >> 8)
#define CLIP6(x) ((((x) & ~16383) == 0) ? (uint8_t)((x) >> 6) : (x) < 0 ? 0 : 255)
#define PUT(yy, uu, vvv, o)                                                                                            \
    do {                                                                                                               \
        int Y_ = (yy), U_ = (uu), V_ = (vvv);                                                                          \
        int r_ = MHI(Y_, 19077) + MHI(V_, 26149) - 14234, g_ = MHI(Y_, 19077) - MHI(U_, 6419) - MHI(V_, 13320) + 8708,  \
            b_ = MHI(Y_, 19077) + MHI(U_, 33050) - 17685;                                                              \
        (o)[0] = CLIP6(r_), (o)[1] = CLIP6(g_), (o)[2] = CLIP6(b_), (o)[3] = 255;                                      \
    } while (0)
        for (int row = 0; row < H; row += (row == 0 ? 1 : 2)) {
            // rows: the first one alone, then pairs (row, row + 1) between chroma rows (row - 1) / 2 and (row + 1) / 2
            const uint8_t* ty = v->Y + (size_t)row * v->ys;
            const uint8_t* by = row == 0 || row + 1 >= H ? NULL : v->Y + (size_t)(row + 1) * v->ys;
            int cu_top = row == 0 ? 0 : (row - 1) / 2, cu_cur = row == 0 ? 0 : (row + 1) / 2;
            if (row != 0 && row + 1 >= H) cu_cur = cu_top; // the last row alone (even height)
            const uint8_t *tu = v->U + (size_t)cu_top * v->uvs, *tv = v->V + (size_t)cu_top * v->uvs;
            const uint8_t *cu = v->U + (size_t)cu_cur * v->uvs, *cv = v->V + (size_t)cu_cur * v->uvs;
            uint8_t* td = rgba + (size_t)row * W * 4;
            uint8_t* bdst = by ? rgba + (size_t)(row + 1) * W * 4 : NULL;
            int last = (W - 1) >> 1;
            uint32_t tl = (uint32_t)tu[0] | (uint32_t)tv[0] << 16, l = (uint32_t)cu[0] | (uint32_t)cv[0] << 16;
            {
                uint32_t u0 = (3 * tl + l + 0x00020002u) >> 2;
                PUT(ty[0], u0 & 0xff, u0 >> 16, td);
            }
            if (bdst) {
                uint32_t u0 = (3 * l + tl + 0x00020002u) >> 2;
                PUT(by[0], u0 & 0xff, u0 >> 16, bdst);
            }
            for (int x = 1; x <= last; x++) {
                uint32_t t = (uint32_t)tu[x] | (uint32_t)tv[x] << 16, u = (uint32_t)cu[x] | (uint32_t)cv[x] << 16;
                uint32_t avg = tl + t + l + u + 0x00080008u;
                uint32_t d12 = (avg + 2 * (t + l)) >> 3, d03 = (avg + 2 * (tl + u)) >> 3;
                uint32_t a0 = (d12 + tl) >> 1, a1 = (d03 + t) >> 1;
                PUT(ty[2 * x - 1], a0 & 0xff, (a0 >> 16) & 0xff, td + (2 * x - 1) * 4);
                PUT(ty[2 * x], a1 & 0xff, (a1 >> 16) & 0xff, td + (2 * x) * 4);
                if (bdst) {
                    uint32_t b0 = (d03 + l) >> 1, b1 = (d12 + u) >> 1;
                    PUT(by[2 * x - 1], b0 & 0xff, (b0 >> 16) & 0xff, bdst + (2 * x - 1) * 4);
                    PUT(by[2 * x], b1 & 0xff, (b1 >> 16) & 0xff, bdst + (2 * x) * 4);
                }
                tl = t, l = u;
            }
            if (!(W & 1)) {
                uint32_t u0 = (3 * tl + l + 0x00020002u) >> 2;
                PUT(ty[W - 1], u0 & 0xff, (u0 >> 16) & 0xff, td + (W - 1) * 4);
                if (bdst) {
                    uint32_t u1 = (3 * l + tl + 0x00020002u) >> 2;
                    PUT(by[W - 1], u1 & 0xff, (u1 >> 16) & 0xff, bdst + (W - 1) * 4);
                }
            }
        }
#undef PUT
#undef CLIP6
#undef MHI
    }
    free(v->Y), free(v->U), free(v->V), free(info), free(above_b), free(above_nz);
    *ow = v->w;
    *oh = v->h;
    free(v);
    return rgba;
}

// ===========================================================================
// Alpha (ALPH) and the container
// ===========================================================================

static bool decode_alpha(const uint8_t* d, size_t n, int w, int h, uint8_t* rgba) {
    if (n < 1) return false;
    int comp = d[0] & 3, filt = (d[0] >> 2) & 3;
    uint8_t* a = malloc((size_t)w * h);
    if (!a) return false;
    if (comp == 0) {
        if (n - 1 < (size_t)w * h) {
            free(a);
            return false;
        }
        memcpy(a, d + 1, (size_t)w * h);
    } else {
        BitR b;
        br_init(&b, d + 1, n - 1);
        uint32_t* px = NULL;
        if (!decode_stream(&b, w, h, true, &px)) {
            free(a);
            return false;
        }
        for (size_t i = 0; i < (size_t)w * h; i++) a[i] = (uint8_t)(px[i] >> 8);
        free(px);
    }
    if (filt) // unfilter: horizontal 1, vertical 2, gradient 3
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                size_t i = (size_t)y * w + x;
                int pred;
                if (x == 0 && y == 0) pred = 0;
                else if (y == 0) pred = a[i - 1];
                else if (x == 0) pred = a[i - w];
                else if (filt == 1) pred = a[i - 1];
                else if (filt == 2) pred = a[i - w];
                else {
                    int g = a[i - 1] + a[i - w] - a[i - w - 1];
                    pred = g < 0 ? 0 : g > 255 ? 255 : g;
                }
                a[i] = (uint8_t)(a[i] + pred);
            }
    for (size_t i = 0; i < (size_t)w * h; i++) rgba[i * 4 + 3] = a[i];
    free(a);
    return true;
}

bool image_decode_webp(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 20 || memcmp(d, "RIFF", 4) || memcmp(d + 8, "WEBP", 4)) goto bad;
    size_t end = (size_t)le32(d + 4) + 8;
    if (end > n) end = n;
    const uint8_t *vp8 = NULL, *vp8l = NULL, *alph = NULL;
    size_t vp8_n = 0, vp8l_n = 0, alph_n = 0;
    for (size_t p = 12; p + 8 <= end;) {
        uint32_t sz = le32(d + p + 4);
        const uint8_t* c = d + p + 8;
        if (sz > end - p - 8) sz = (uint32_t)(end - p - 8);
        if (!memcmp(d + p, "VP8 ", 4) && !vp8 && !vp8l) vp8 = c, vp8_n = sz;
        else if (!memcmp(d + p, "VP8L", 4) && !vp8 && !vp8l) vp8l = c, vp8l_n = sz;
        else if (!memcmp(d + p, "ALPH", 4) && !alph) alph = c, alph_n = sz;
        else if (!memcmp(d + p, "ANMF", 4) && sz > 16 && !vp8 && !vp8l) { // the first frame of an animation: its chunks
            for (size_t q = 16; q + 8 <= sz;) {
                uint32_t s2 = le32(c + q + 4);
                if (s2 > sz - q - 8) break;
                if (!memcmp(c + q, "VP8 ", 4)) vp8 = c + q + 8, vp8_n = s2;
                else if (!memcmp(c + q, "VP8L", 4)) vp8l = c + q + 8, vp8l_n = s2;
                else if (!memcmp(c + q, "ALPH", 4)) alph = c + q + 8, alph_n = s2;
                q += 8 + s2 + (s2 & 1);
            }
        }
        p += 8 + sz + (sz & 1);
    }
    if (vp8l) {
        int w = 0, h = 0;
        uint32_t* px = vp8l_decode(vp8l, vp8l_n, &w, &h);
        if (!px || !imgr_alloc8(out, w, h, err, cap)) {
            free(px);
            goto bad;
        }
        for (size_t i = 0; i < (size_t)w * h; i++) {
            uint32_t q = px[i];
            uint8_t* o = out->rgba8 + i * 4;
            o[0] = (uint8_t)(q >> 16), o[1] = (uint8_t)(q >> 8), o[2] = (uint8_t)q, o[3] = (uint8_t)(q >> 24);
        }
        free(px);
        return true;
    }
    if (vp8) {
        int w = 0, h = 0;
        uint8_t* px = vp8_decode(vp8, vp8_n, &w, &h, err, cap);
        if (!px) goto bad;
        out->rgba8 = px;
        out->w = w;
        out->h = h;
        if (alph && !decode_alpha(alph, alph_n, w, h, px)) {
            image_decoded_free(out);
            goto bad;
        }
        return true;
    }
bad:
    if (err && cap && !err[0]) imgr_err(err, cap, N_("Arquivo WebP danificado."));
    return false;
}

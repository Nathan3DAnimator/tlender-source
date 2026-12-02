// WebP writer: the lossless format (VP8L) of the WebP spec, our own encoder. Subtract-green and predictor transforms
// (modes L, T, average, Select and the two clamped gradients, chosen per 32x32 block), LZ77 with linear distances over
// the residuals, and length-limited prefix codes. Quality below 100 also writes lossless (VP8's lossy coder is not
// implemented): the file is larger, never worse.
#include "imageout_internal.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct BitW {
    OBuf* b;
    uint64_t acc;
    int n;
} BitW;

static void bw_put(BitW* w, uint32_t v, int bits) {
    if (bits == 0) return;
    w->acc |= (uint64_t)(v & ((1u << bits) - 1)) << w->n;
    w->n += bits;
    while (w->n >= 8) {
        ob_u8(w->b, (int)(w->acc & 255));
        w->acc >>= 8;
        w->n -= 8;
    }
}

static void bw_flush(BitW* w) {
    if (w->n > 0) ob_u8(w->b, (int)(w->acc & 255));
    w->acc = 0;
    w->n = 0;
}

// --- Prefix codes ----------------------------------------------------------------------------------------------------
typedef struct Code {
    int n;          // alphabet size
    uint8_t* len;   // code lengths
    uint16_t* code; // canonical codes, bit-reversed for the LSB-first stream
    int used;       // symbols with a nonzero frequency
    int sym[2];     // the first two of them (simple codes)
} Code;

// Huffman code lengths limited to max_len (frequencies scaled down until they fit)
static void build_lengths(const uint32_t* freq, int n, int max_len, uint8_t* len) {
    uint32_t* f = malloc(n * sizeof(uint32_t));
    int* parent = malloc(2 * n * sizeof(int));
    uint64_t* w = malloc(2 * n * sizeof(uint64_t));
    int* heap = malloc(2 * n * sizeof(int));
    memcpy(f, freq, n * sizeof(uint32_t));
    for (;;) {
        memset(len, 0, (size_t)n);
        int nodes = 0, hn = 0;
        for (int i = 0; i < n; i++)
            if (f[i]) {
                w[i] = f[i];
                parent[i] = -1;
                heap[hn++] = i;
            }
        if (hn <= 1) {
            if (hn == 1) len[heap[0]] = 1;
            break;
        }
        nodes = n;
        // simple O(n^2)-free heap of indices by weight
#define HLESS(a, b) (w[a] < w[b] || (w[a] == w[b] && a < b))
        for (int i = hn / 2 - 1; i >= 0; i--) {
            int k = i;
            for (;;) {
                int l = 2 * k + 1, r = l + 1, m = k;
                if (l < hn && HLESS(heap[l], heap[m])) m = l;
                if (r < hn && HLESS(heap[r], heap[m])) m = r;
                if (m == k) break;
                int t = heap[k];
                heap[k] = heap[m];
                heap[m] = t;
                k = m;
            }
        }
        while (hn > 1) {
            int a = heap[0];
            heap[0] = heap[--hn];
            for (int k = 0;;) {
                int l = 2 * k + 1, r = l + 1, m = k;
                if (l < hn && HLESS(heap[l], heap[m])) m = l;
                if (r < hn && HLESS(heap[r], heap[m])) m = r;
                if (m == k) break;
                int t = heap[k];
                heap[k] = heap[m];
                heap[m] = t;
                k = m;
            }
            int b = heap[0];
            int c = nodes++;
            w[c] = w[a] + w[b];
            parent[c] = -1;
            parent[a] = parent[b] = c;
            heap[0] = c;
            for (int k = 0;;) {
                int l = 2 * k + 1, r = l + 1, m = k;
                if (l < hn && HLESS(heap[l], heap[m])) m = l;
                if (r < hn && HLESS(heap[r], heap[m])) m = r;
                if (m == k) break;
                int t = heap[k];
                heap[k] = heap[m];
                heap[m] = t;
                k = m;
            }
        }
#undef HLESS
        int maxl = 0;
        for (int i = 0; i < n; i++) {
            if (!f[i]) continue;
            int d = 0;
            for (int p = parent[i]; p >= 0; p = parent[p]) d++;
            len[i] = (uint8_t)d;
            if (d > maxl) maxl = d;
        }
        if (maxl <= max_len) break;
        for (int i = 0; i < n; i++)
            if (f[i]) f[i] = (f[i] >> 1) | 1;
    }
    free(f);
    free(parent);
    free(w);
    free(heap);
}

static void make_codes(const uint8_t* len, int n, uint16_t* code) {
    int count[17] = { 0 }, next[17] = { 0 };
    for (int i = 0; i < n; i++) count[len[i]]++;
    count[0] = 0;
    int c = 0;
    for (int l = 1; l <= 16; l++) {
        c = (c + count[l - 1]) << 1;
        next[l] = c;
    }
    for (int i = 0; i < n; i++) {
        int l = len[i];
        if (!l) {
            code[i] = 0;
            continue;
        }
        int v = next[l]++, r = 0;
        for (int k = 0; k < l; k++) r |= ((v >> k) & 1) << (l - 1 - k);
        code[i] = (uint16_t)r;
    }
}

static bool code_init(Code* c, const uint32_t* freq, int n) {
    c->n = n;
    c->len = calloc((size_t)n, 1);
    c->code = calloc((size_t)n, sizeof(uint16_t));
    if (!c->len || !c->code) return false;
    c->used = 0;
    c->sym[0] = c->sym[1] = 0;
    for (int i = 0; i < n; i++)
        if (freq[i]) {
            if (c->used < 2) c->sym[c->used] = i;
            c->used++;
        }
    if (c->used <= 2 && c->sym[0] < 256 && c->sym[1] < 256) { // simple code: 0 or 1 bit per symbol
        if (c->used == 2) {
            c->len[c->sym[0]] = c->len[c->sym[1]] = 1;
            c->code[c->sym[1]] = 1;
        }
        return true;
    }
    build_lengths(freq, n, 15, c->len);
    if (c->used == 1) // a lone symbol of a normal code would read as 0 bits: give it a 1-bit partner
        c->len[c->sym[0] == 0 ? 1 : 0] = 1;
    make_codes(c->len, n, c->code);
    return true;
}

static void code_free(Code* c) {
    free(c->len);
    free(c->code);
}

static inline void put_sym(BitW* w, const Code* c, int s) {
    if (c->used <= 2 && c->sym[0] < 256 && c->sym[1] < 256) {
        if (c->used == 2) bw_put(w, s == c->sym[1], 1);
        return;
    }
    bw_put(w, c->code[s], c->len[s]);
}

static const uint8_t CL_ORDER[19] = { 17, 18, 0, 1, 2, 3, 4, 5, 16, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15 };

static void write_code(BitW* w, const Code* c) {
    if (c->used <= 2 && c->sym[0] < 256 && c->sym[1] < 256) { // simple code
        bw_put(w, 1, 1);
        bw_put(w, c->used == 2 ? 1 : 0, 1);
        int s0 = c->sym[0];
        bool eight = s0 > 1;
        bw_put(w, eight, 1);
        bw_put(w, (uint32_t)s0, eight ? 8 : 1);
        if (c->used == 2) bw_put(w, (uint32_t)c->sym[1], 8);
        return;
    }
    bw_put(w, 0, 1); // normal code
    // the code lengths run-length coded with 16 (repeat the previous nonzero), 17 and 18 (zeros)
    int* tok = malloc(sizeof(int) * c->n * 2);
    int nt = 0, prev = 8;
    for (int i = 0; i < c->n;) {
        int l = c->len[i], run = 1;
        while (i + run < c->n && c->len[i + run] == l) run++;
        if (l == 0 && run >= 3) {
            int r = run;
            while (r >= 3) {
                int k = r > 138 ? 138 : r;
                if (k >= 11) tok[nt++] = 18 | (k - 11) << 8;
                else tok[nt++] = 17 | (k - 3) << 8;
                r -= k;
            }
            for (; r > 0; r--) tok[nt++] = 0;
            i += run;
            continue;
        }
        if (l != 0) {
            int r = run;
            if (l != prev) {
                tok[nt++] = l;
                r--;
                prev = l;
            }
            while (r >= 3) {
                int k = r > 6 ? 6 : r;
                tok[nt++] = 16 | (k - 3) << 8;
                r -= k;
            }
            for (; r > 0; r--) tok[nt++] = l;
            i += run;
            continue;
        }
        tok[nt++] = 0;
        i++;
    }
    uint32_t cfreq[19] = { 0 };
    for (int i = 0; i < nt; i++) cfreq[tok[i] & 255]++;
    uint8_t clen[19];
    uint16_t ccode[19];
    build_lengths(cfreq, 19, 7, clen);
    int used = 0;
    for (int i = 0; i < 19; i++) used += clen[i] != 0;
    if (used == 1) // a single code length symbol still needs a 1-bit code
        for (int i = 0; i < 19; i++)
            if (!clen[i]) {
                clen[i] = 1;
                break;
            }
    for (int i = 0; i < 19; i++)
        if (clen[i] && used == 1 && cfreq[i] == 0) clen[i] = 1;
    make_codes(clen, 19, ccode);
    int ncl = 19;
    while (ncl > 4 && clen[CL_ORDER[ncl - 1]] == 0) ncl--;
    bw_put(w, (uint32_t)(ncl - 4), 4);
    for (int i = 0; i < ncl; i++) bw_put(w, clen[CL_ORDER[i]], 3);
    bw_put(w, 0, 1); // max_symbol = the whole alphabet
    for (int i = 0; i < nt; i++) {
        int s = tok[i] & 255, extra = tok[i] >> 8;
        bw_put(w, ccode[s], clen[s]);
        if (s == 16) bw_put(w, (uint32_t)extra, 2);
        else if (s == 17) bw_put(w, (uint32_t)extra, 3);
        else if (s == 18) bw_put(w, (uint32_t)extra, 7);
    }
    free(tok);
}

// --- LZ77 + entropy coding of an ARGB image ---------------------------------------------------------------------------
// value >= 1 -> prefix code and its extra bits (the spec's PrefixEncode)
static void prefix_encode(int value, int* code, int* nbits, int* bits) {
    if (value <= 4) {
        *code = value - 1;
        *nbits = 0;
        *bits = 0;
        return;
    }
    int v = value - 1, hb = 31;
    while (!(v >> hb)) hb--;
    int second = (v >> (hb - 1)) & 1;
    *nbits = hb - 1;
    *bits = v & ((1 << *nbits) - 1);
    *code = 2 * hb + second;
}

typedef struct Tok {
    uint32_t argb; // literal
    int len, dist; // backward reference when len > 0
} Tok;

#define HASH_BITS 16
#define MAX_LEN 4096
#define MAX_DIST ((1 << 20) - 120)

static int lz77(const uint32_t* px, int n, Tok* out) {
    int* head = malloc(sizeof(int) * (1 << HASH_BITS));
    int* prev = malloc(sizeof(int) * (size_t)n);
    memset(head, -1, sizeof(int) * (1 << HASH_BITS));
    int nt = 0;
    for (int i = 0; i < n;) {
        int best_len = 0, best_dist = 0;
        if (i + 2 < n) {
            uint32_t h = (px[i] * 0x9E3779B1u ^ px[i + 1] * 0x85EBCA6Bu) >> (32 - HASH_BITS);
            int cand = head[h], tries = 16;
            while (cand >= 0 && tries-- > 0 && i - cand <= MAX_DIST) {
                int l = 0;
                while (i + l < n && l < MAX_LEN && px[cand + l] == px[i + l]) l++;
                if (l > best_len) {
                    best_len = l;
                    best_dist = i - cand;
                }
                cand = prev[cand];
            }
            prev[i] = head[h];
            head[h] = i;
        }
        if (best_len >= 3) {
            out[nt++] = (Tok){ 0, best_len, best_dist };
            for (int k = 1; k < best_len && i + k + 2 < n; k++) { // keep the chains going inside the match
                uint32_t h = (px[i + k] * 0x9E3779B1u ^ px[i + k + 1] * 0x85EBCA6Bu) >> (32 - HASH_BITS);
                prev[i + k] = head[h];
                head[h] = i + k;
            }
            i += best_len;
        } else {
            out[nt++] = (Tok){ px[i], 0, 0 };
            i++;
        }
    }
    free(head);
    free(prev);
    return nt;
}

// An entropy-coded image: no color cache, (main image: no meta prefix codes), 5 prefix codes, the tokens.
static bool write_entropy_image(BitW* w, const uint32_t* px, int n, bool main_image) {
    Tok* tok = malloc(sizeof(Tok) * (size_t)n);
    if (!tok) return false;
    int nt = lz77(px, n, tok);
    static uint32_t freq[5][280];
    memset(freq, 0, sizeof freq);
    for (int i = 0; i < nt; i++) {
        if (tok[i].len) {
            int c, nb, b;
            prefix_encode(tok[i].len, &c, &nb, &b);
            freq[0][256 + c]++;
            prefix_encode(tok[i].dist + 120, &c, &nb, &b);
            freq[4][c]++;
        } else {
            uint32_t a = tok[i].argb;
            freq[0][(a >> 8) & 255]++;
            freq[1][(a >> 16) & 255]++;
            freq[2][a & 255]++;
            freq[3][a >> 24]++;
        }
    }
    static const int SIZES[5] = { 280, 256, 256, 256, 40 };
    Code codes[5];
    bool ok = true;
    for (int k = 0; k < 5; k++) ok = code_init(&codes[k], freq[k], SIZES[k]) && ok;
    bw_put(w, 0, 1); // no color cache
    if (main_image) bw_put(w, 0, 1); // no meta prefix codes: one group
    for (int k = 0; k < 5 && ok; k++) write_code(w, &codes[k]);
    for (int i = 0; i < nt && ok; i++) {
        if (tok[i].len) {
            int c, nb, b;
            prefix_encode(tok[i].len, &c, &nb, &b);
            put_sym(w, &codes[0], 256 + c);
            bw_put(w, (uint32_t)b, nb);
            prefix_encode(tok[i].dist + 120, &c, &nb, &b);
            put_sym(w, &codes[4], c);
            bw_put(w, (uint32_t)b, nb);
        } else {
            uint32_t a = tok[i].argb;
            put_sym(w, &codes[0], (a >> 8) & 255);
            put_sym(w, &codes[1], (a >> 16) & 255);
            put_sym(w, &codes[2], a & 255);
            put_sym(w, &codes[3], a >> 24);
        }
    }
    for (int k = 0; k < 5; k++) code_free(&codes[k]);
    free(tok);
    return ok;
}

// --- Predictor transform -----------------------------------------------------------------------------------------------
static inline uint32_t avg2(uint32_t a, uint32_t b) { return (((a ^ b) & 0xFEFEFEFEu) >> 1) + (a & b); }
static inline int clamp255(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

static uint32_t predict(int mode, uint32_t L, uint32_t T, uint32_t TL) {
    switch (mode) {
    case 1: return L;
    case 2: return T;
    case 7: return avg2(L, T);
    case 11: {
        int pl = 0, pt = 0;
        for (int s = 0; s < 32; s += 8) {
            int l = (L >> s) & 255, t = (T >> s) & 255, tl = (TL >> s) & 255, p = l + t - tl;
            pl += abs(p - l);
            pt += abs(p - t);
        }
        return pl < pt ? L : T;
    }
    case 12: {
        uint32_t r = 0;
        for (int s = 0; s < 32; s += 8)
            r |= (uint32_t)clamp255((int)((L >> s) & 255) + (int)((T >> s) & 255) - (int)((TL >> s) & 255)) << s;
        return r;
    }
    case 13: {
        uint32_t a = avg2(L, T), r = 0;
        for (int s = 0; s < 32; s += 8) {
            int x = (a >> s) & 255, y = (TL >> s) & 255;
            r |= (uint32_t)clamp255(x + (x - y) / 2) << s;
        }
        return r;
    }
    default: return 0xFF000000u;
    }
}

static inline uint32_t sub_argb(uint32_t a, uint32_t b) {
    return (((a | 0x00FF00FFu) - (b & 0xFF00FF00u)) & 0xFF00FF00u) | (((a | 0xFF00FF00u) - (b & 0x00FF00FFu)) & 0x00FF00FFu);
}

#define PRED_BITS 5

bool imo_webp(OBuf* b, const OutImage* im, const OutputSettings* o, char* err, size_t cap) {
    int w = im->w, h = im->h;
    if (w > 16384 || h > 16384) {
        if (err && cap) snprintf(err, cap, "%s", N_("WebP vai até 16384 x 16384 pixels"));
        return false;
    }
    int comps = imo_comps(o->color_mode);
    float* s = imo_samples(im, comps, false);
    size_t n = (size_t)w * h;
    uint32_t* argb = malloc(n * 4);
    uint32_t* res = malloc(n * 4);
    if (!s || !argb || !res) {
        free(s);
        free(argb);
        free(res);
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        const float* c = s + i * comps;
        int r, g, bl, a = 255;
        if (comps == 1) r = g = bl = (int)(c[0] <= 0 ? 0 : c[0] >= 1 ? 255 : c[0] * 255.0f + 0.5f);
        else {
            r = (int)(c[0] <= 0 ? 0 : c[0] >= 1 ? 255 : c[0] * 255.0f + 0.5f);
            g = (int)(c[1] <= 0 ? 0 : c[1] >= 1 ? 255 : c[1] * 255.0f + 0.5f);
            bl = (int)(c[2] <= 0 ? 0 : c[2] >= 1 ? 255 : c[2] * 255.0f + 0.5f);
            if (comps == 4) a = (int)(c[3] <= 0 ? 0 : c[3] >= 1 ? 255 : c[3] * 255.0f + 0.5f);
        }
        // subtract green
        argb[i] = (uint32_t)a << 24 | (uint32_t)((r - g) & 255) << 16 | (uint32_t)g << 8 | (uint32_t)((bl - g) & 255);
    }
    free(s);
    // predictor modes per block: the smallest sum of residual magnitudes
    int bw_ = (w + (1 << PRED_BITS) - 1) >> PRED_BITS, bh = (h + (1 << PRED_BITS) - 1) >> PRED_BITS;
    uint32_t* modes = malloc(sizeof(uint32_t) * (size_t)bw_ * bh);
    static const int CANDIDATES[6] = { 1, 2, 7, 11, 12, 13 };
    for (int by = 0; by < bh; by++)
        for (int bx = 0; bx < bw_; bx++) {
            int best = 11;
            long best_cost = -1;
            for (int ci = 0; ci < 6; ci++) {
                int m = CANDIDATES[ci];
                long cost = 0;
                for (int y = by << PRED_BITS; y < h && y < (by + 1) << PRED_BITS; y++)
                    for (int x = bx << PRED_BITS; x < w && x < (bx + 1) << PRED_BITS; x++) {
                        if (x == 0 || y == 0) continue;
                        size_t i = (size_t)y * w + x;
                        uint32_t r = sub_argb(argb[i], predict(m, argb[i - 1], argb[i - w], argb[i - w - 1]));
                        for (int k = 0; k < 32; k += 8) {
                            int v = (r >> k) & 255;
                            cost += v < 128 ? v : 256 - v;
                        }
                    }
                if (best_cost < 0 || cost < best_cost) {
                    best_cost = cost;
                    best = m;
                }
            }
            modes[(size_t)by * bw_ + bx] = (uint32_t)best << 8 | 0xFF000000u;
        }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            size_t i = (size_t)y * w + x;
            uint32_t p;
            if (x == 0 && y == 0) p = 0xFF000000u; // the spec's fixed predictions of the first row and column
            else if (y == 0) p = argb[i - 1];
            else if (x == 0) p = argb[i - w];
            else p = predict((int)((modes[(size_t)(y >> PRED_BITS) * bw_ + (x >> PRED_BITS)] >> 8) & 255), argb[i - 1],
                             argb[i - w], argb[i - w - 1]);
            res[i] = sub_argb(argb[i], p);
        }
    free(argb);
    // the bitstream
    OBuf vp8l = { 0 };
    BitW bw = { &vp8l, 0, 0 };
    bw_put(&bw, 0x2F, 8);
    bw_put(&bw, (uint32_t)(w - 1), 14);
    bw_put(&bw, (uint32_t)(h - 1), 14);
    bw_put(&bw, comps == 4, 1); // alpha is used
    bw_put(&bw, 0, 3);          // version
    bw_put(&bw, 1, 1);          // transform: subtract green
    bw_put(&bw, 2, 2);
    bw_put(&bw, 1, 1); // transform: predictor
    bw_put(&bw, 0, 2);
    bw_put(&bw, PRED_BITS - 2, 3);
    bool ok = write_entropy_image(&bw, modes, bw_ * bh, false);
    bw_put(&bw, 0, 1); // no more transforms
    ok = ok && write_entropy_image(&bw, res, (int)n, true);
    bw_flush(&bw);
    free(modes);
    free(res);
    if (!ok || vp8l.fail) {
        free(vp8l.p);
        return false;
    }
    size_t chunk = vp8l.n + (vp8l.n & 1);
    ob_put(b, "RIFF", 4);
    ob_u32le(b, (uint32_t)(4 + 8 + chunk));
    ob_put(b, "WEBPVP8L", 8);
    ob_u32le(b, (uint32_t)vp8l.n);
    ob_put(b, vp8l.p, vp8l.n);
    if (vp8l.n & 1) ob_u8(b, 0);
    free(vp8l.p);
    return true;
}

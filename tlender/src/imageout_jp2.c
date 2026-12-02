// JPEG 2000 writer (Part 1): one tile, the reversible color transform (RCT) and the reversible 5/3 wavelet, no
// quantization, 64x64 code blocks coded by EBCOT (the MQ arithmetic coder, the significance / refinement / cleanup
// passes of Annex D, one codeword segment per block), one quality layer in LRCP packets with tag trees (Annex B).
// Quality 100 is lossless; below it the lowest bit planes of every block are left out (truncation, like rate
// control). JP2 wraps the codestream in the boxes of Annex I (sRGB or greyscale, cdef for alpha); J2K is the bare
// codestream.
#include "imageout_internal.h"
#include "i18n.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- MQ coder (Annex C) ------------------------------------------------------------------------------------------------
static const struct {
    uint16_t qe;
    uint8_t nmps, nlps, sw;
} MQ[47] = {
    { 0x5601, 1, 1, 1 },   { 0x3401, 2, 6, 0 },   { 0x1801, 3, 9, 0 },   { 0x0AC1, 4, 12, 0 },  { 0x0521, 5, 29, 0 },
    { 0x0221, 38, 33, 0 }, { 0x5601, 7, 6, 1 },   { 0x5401, 8, 14, 0 },  { 0x4801, 9, 14, 0 },  { 0x3801, 10, 14, 0 },
    { 0x3001, 11, 17, 0 }, { 0x2401, 12, 18, 0 }, { 0x1C01, 13, 20, 0 }, { 0x1601, 29, 21, 0 }, { 0x5601, 15, 14, 1 },
    { 0x5401, 16, 14, 0 }, { 0x5101, 17, 15, 0 }, { 0x4801, 18, 16, 0 }, { 0x3801, 19, 17, 0 }, { 0x3401, 20, 18, 0 },
    { 0x3001, 21, 19, 0 }, { 0x2801, 22, 19, 0 }, { 0x2401, 23, 20, 0 }, { 0x2201, 24, 21, 0 }, { 0x1C01, 25, 22, 0 },
    { 0x1801, 26, 23, 0 }, { 0x1601, 27, 24, 0 }, { 0x1401, 28, 25, 0 }, { 0x1201, 29, 26, 0 }, { 0x1101, 30, 27, 0 },
    { 0x0AC1, 31, 28, 0 }, { 0x09C1, 32, 29, 0 }, { 0x08A1, 33, 30, 0 }, { 0x0521, 34, 31, 0 }, { 0x0441, 35, 32, 0 },
    { 0x02A1, 36, 33, 0 }, { 0x0221, 37, 34, 0 }, { 0x0141, 38, 35, 0 }, { 0x0111, 39, 36, 0 }, { 0x0085, 40, 37, 0 },
    { 0x0049, 41, 38, 0 }, { 0x0025, 42, 39, 0 }, { 0x0015, 43, 40, 0 }, { 0x0009, 44, 41, 0 }, { 0x0005, 45, 42, 0 },
    { 0x0001, 45, 43, 0 }, { 0x5601, 46, 46, 0 },
};

enum { CX_ZC = 0, CX_SC = 9, CX_MR = 14, CX_RL = 17, CX_UNI = 18, CX_COUNT = 19 };

typedef struct Mqc {
    uint8_t* buf; // buf[0] is the byte before the start (0); the data starts at buf[1]
    size_t bp, cap;
    uint32_t a, c;
    int ct;
    uint8_t st[CX_COUNT], mps[CX_COUNT];
    bool fail;
} Mqc;

static void mq_init(Mqc* m) {
    m->bp = 0;
    m->buf[0] = 0;
    m->a = 0x8000;
    m->c = 0;
    m->ct = 12;
    m->fail = false;
    memset(m->st, 0, sizeof m->st);
    memset(m->mps, 0, sizeof m->mps);
    m->st[CX_ZC] = 4;
    m->st[CX_RL] = 3;
    m->st[CX_UNI] = 46;
}

static inline void mq_put(Mqc* m, uint8_t v) {
    if (m->bp + 1 >= m->cap) {
        m->fail = true;
        return;
    }
    m->buf[++m->bp] = v;
}

static void mq_byteout(Mqc* m) {
    if (m->buf[m->bp] == 0xFF) {
        mq_put(m, (uint8_t)(m->c >> 20));
        m->c &= 0xFFFFF;
        m->ct = 7;
    } else if ((m->c & 0x8000000) == 0) {
        mq_put(m, (uint8_t)(m->c >> 19));
        m->c &= 0x7FFFF;
        m->ct = 8;
    } else {
        m->buf[m->bp]++;
        if (m->buf[m->bp] == 0xFF) {
            m->c &= 0x7FFFFFF;
            mq_put(m, (uint8_t)(m->c >> 20));
            m->c &= 0xFFFFF;
            m->ct = 7;
        } else {
            mq_put(m, (uint8_t)(m->c >> 19));
            m->c &= 0x7FFFF;
            m->ct = 8;
        }
    }
}

static inline void mq_renorm(Mqc* m) {
    do {
        m->a <<= 1;
        m->c <<= 1;
        if (--m->ct == 0) mq_byteout(m);
    } while ((m->a & 0x8000) == 0);
}

static void mq_encode(Mqc* m, int cx, int d) {
    int s = m->st[cx];
    uint32_t qe = MQ[s].qe;
    m->a -= qe;
    if (d == m->mps[cx]) {
        if ((m->a & 0x8000) == 0) {
            if (m->a < qe) m->a = qe;
            else m->c += qe;
            m->st[cx] = MQ[s].nmps;
            mq_renorm(m);
        } else {
            m->c += qe;
        }
    } else {
        if (m->a < qe) m->c += qe;
        else m->a = qe;
        if (MQ[s].sw) m->mps[cx] ^= 1;
        m->st[cx] = MQ[s].nlps;
        mq_renorm(m);
    }
}

// Terminates the codeword; returns its length (a final 0xFF is not part of it)
static size_t mq_flush(Mqc* m) {
    uint32_t tempc = m->c + m->a;
    m->c |= 0xFFFF;
    if (m->c >= tempc) m->c -= 0x8000;
    m->c <<= m->ct;
    mq_byteout(m);
    m->c <<= m->ct;
    mq_byteout(m);
    return m->buf[m->bp] == 0xFF ? m->bp - 1 : m->bp;
}

// --- Tier-1: one code block ---------------------------------------------------------------------------------------------
enum { F_SIG = 1, F_NEG = 2, F_PI = 4, F_REF = 8 };

typedef struct Blk {
    int w, h, orient; // orient: 0 LL, 1 HL (high in x), 2 LH (high in y), 3 HH
    const int32_t* src;
    int stride;
    uint32_t* mag;
    uint8_t* f; // (w + 2) x (h + 2) flags, one pixel of border
} Blk;

#define FL(b, x, y) (b)->f[((y) + 1) * ((b)->w + 2) + (x) + 1]

static int zc_ctx(const Blk* b, int x, int y) {
    int fs = b->w + 2;
    const uint8_t* p = &b->f[(y + 1) * fs + x + 1];
    int h = (p[-1] & F_SIG) + (p[1] & F_SIG);
    int v = (p[-fs] & F_SIG) + (p[fs] & F_SIG);
    int d = (p[-fs - 1] & F_SIG) + (p[-fs + 1] & F_SIG) + (p[fs - 1] & F_SIG) + (p[fs + 1] & F_SIG);
    if (b->orient == 3) {
        int hv = h + v;
        if (d >= 3) return 8;
        if (d == 2) return hv >= 1 ? 7 : 6;
        if (d == 1) return hv >= 2 ? 5 : hv == 1 ? 4 : 3;
        return hv >= 2 ? 2 : hv == 1 ? 1 : 0;
    }
    if (b->orient == 1) { // HL: the vertical neighbors lead (Table D.1)
        int t = h;
        h = v;
        v = t;
    }
    if (h == 2) return 8;
    if (h == 1) return v >= 1 ? 7 : d >= 1 ? 6 : 5;
    if (v == 2) return 4;
    if (v == 1) return 3;
    return d >= 2 ? 2 : d == 1 ? 1 : 0;
}

static void code_sign(Mqc* m, const Blk* b, int x, int y) {
    int fs = b->w + 2;
    const uint8_t* p = &b->f[(y + 1) * fs + x + 1];
#define CONTRIB(q) ((q & F_SIG) ? ((q & F_NEG) ? -1 : 1) : 0)
    int H = CONTRIB(p[-1]) + CONTRIB(p[1]);
    int V = CONTRIB(p[-fs]) + CONTRIB(p[fs]);
#undef CONTRIB
    H = H > 1 ? 1 : H < -1 ? -1 : H;
    V = V > 1 ? 1 : V < -1 ? -1 : V;
    int cx, xorbit = 0;
    if (H == 1) cx = V == 1 ? 13 : V == 0 ? 12 : 11;
    else if (H == 0) {
        cx = V == 0 ? 9 : 10;
        xorbit = V == -1;
    } else {
        cx = V == 1 ? 11 : V == 0 ? 12 : 13;
        xorbit = 1;
    }
    int neg = (FL(b, x, y) & F_NEG) ? 1 : 0;
    mq_encode(m, cx, neg ^ xorbit);
}

static inline bool any_sig_neighbor(const Blk* b, int x, int y) {
    int fs = b->w + 2;
    const uint8_t* p = &b->f[(y + 1) * fs + x + 1];
    return ((p[-1] | p[1] | p[-fs] | p[fs] | p[-fs - 1] | p[-fs + 1] | p[fs - 1] | p[fs + 1]) & F_SIG) != 0;
}

static void become_sig(Mqc* m, Blk* b, int x, int y) {
    code_sign(m, b, x, y);
    FL(b, x, y) |= F_SIG;
}

// Encodes the block's bit planes from numbps-1 down to stop; returns the passes and sets *len.
static int t1_encode(Mqc* m, Blk* b, int numbps, int stop, size_t* len) {
    mq_init(m);
    int passes = 0;
    for (int bp = numbps - 1; bp >= stop; bp--) {
        uint32_t bit = 1u << bp;
        if (bp != numbps - 1) {
            // significance propagation
            for (int y0 = 0; y0 < b->h; y0 += 4)
                for (int x = 0; x < b->w; x++)
                    for (int y = y0; y < y0 + 4 && y < b->h; y++) {
                        uint8_t* f = &FL(b, x, y);
                        if ((*f & F_SIG) || !any_sig_neighbor(b, x, y)) continue;
                        int v = (b->mag[y * b->w + x] & bit) != 0;
                        mq_encode(m, CX_ZC + zc_ctx(b, x, y), v);
                        *f |= F_PI;
                        if (v) become_sig(m, b, x, y);
                    }
            passes++;
            // magnitude refinement
            for (int y0 = 0; y0 < b->h; y0 += 4)
                for (int x = 0; x < b->w; x++)
                    for (int y = y0; y < y0 + 4 && y < b->h; y++) {
                        uint8_t* f = &FL(b, x, y);
                        if (!(*f & F_SIG) || (*f & F_PI)) continue;
                        int cx = (*f & F_REF) ? 16 : any_sig_neighbor(b, x, y) ? 15 : 14;
                        mq_encode(m, cx, (b->mag[y * b->w + x] & bit) != 0);
                        *f |= F_REF;
                    }
            passes++;
        }
        // cleanup
        for (int y0 = 0; y0 < b->h; y0 += 4)
            for (int x = 0; x < b->w; x++) {
                int y = y0;
                if (y0 + 3 < b->h) {
                    bool rl = true;
                    for (int k = 0; k < 4 && rl; k++) {
                        uint8_t f = FL(b, x, y0 + k);
                        rl = !(f & (F_SIG | F_PI)) && !any_sig_neighbor(b, x, y0 + k);
                    }
                    if (rl) {
                        int first = -1;
                        for (int k = 0; k < 4; k++)
                            if (b->mag[(y0 + k) * b->w + x] & bit) {
                                first = k;
                                break;
                            }
                        if (first < 0) {
                            mq_encode(m, CX_RL, 0);
                            continue;
                        }
                        mq_encode(m, CX_RL, 1);
                        mq_encode(m, CX_UNI, first >> 1);
                        mq_encode(m, CX_UNI, first & 1);
                        become_sig(m, b, x, y0 + first);
                        y = y0 + first + 1;
                    }
                }
                for (; y < y0 + 4 && y < b->h; y++) {
                    uint8_t* f = &FL(b, x, y);
                    if (*f & (F_SIG | F_PI)) continue;
                    int v = (b->mag[y * b->w + x] & bit) != 0;
                    mq_encode(m, CX_ZC + zc_ctx(b, x, y), v);
                    if (v) become_sig(m, b, x, y);
                }
            }
        passes++;
        for (int y = 0; y < b->h; y++)
            for (int x = 0; x < b->w; x++) FL(b, x, y) &= (uint8_t)~F_PI;
    }
    *len = mq_flush(m);
    return passes;
}

// --- Tier-2: tag trees and packet headers ----------------------------------------------------------------------------
typedef struct TagNode {
    int value, low;
    bool known;
    int parent;
} TagNode;

typedef struct TagTree {
    TagNode* n;
    int count, leaves_w;
} TagTree;

static bool tag_init(TagTree* t, int w, int h) {
    int total = 0, lw = w, lh = h;
    for (;;) {
        total += lw * lh;
        if (lw * lh <= 1) break;
        lw = (lw + 1) / 2;
        lh = (lh + 1) / 2;
    }
    t->n = calloc((size_t)total, sizeof(TagNode));
    if (!t->n) return false;
    t->count = total;
    t->leaves_w = w;
    int base = 0, pw = w, ph = h;
    while (pw * ph > 1) {
        int nw = (pw + 1) / 2, nh = (ph + 1) / 2, nbase = base + pw * ph;
        for (int y = 0; y < ph; y++)
            for (int x = 0; x < pw; x++) t->n[base + y * pw + x].parent = nbase + (y / 2) * nw + x / 2;
        base = nbase;
        pw = nw;
        ph = nh;
    }
    t->n[total - 1].parent = -1;
    for (int i = 0; i < total; i++) t->n[i].value = 999;
    return true;
}

static void tag_set(TagTree* t, int leaf, int v) {
    for (int i = leaf; i >= 0 && t->n[i].value > v; i = t->n[i].parent) t->n[i].value = v;
}

typedef struct Bio {
    OBuf* o;
    uint32_t buf;
    int ct;
} Bio;

static void bio_byteout(Bio* b) {
    b->buf = (b->buf << 8) & 0xFFFF;
    b->ct = b->buf == 0xFF00 ? 7 : 8;
    ob_u8(b->o, (int)(b->buf >> 8));
}
static void bio_put(Bio* b, int bit) {
    if (b->ct == 0) bio_byteout(b);
    b->ct--;
    b->buf |= (uint32_t)(bit & 1) << b->ct;
}
static void bio_bits(Bio* b, uint32_t v, int n) {
    for (int i = n - 1; i >= 0; i--) bio_put(b, (v >> i) & 1);
}
static void bio_flush(Bio* b) {
    bio_byteout(b);
    if (b->ct == 7) bio_byteout(b);
}

static void tag_encode(TagTree* t, Bio* b, int leaf, int threshold) {
    int stack[32], sp = 0;
    for (int i = leaf; i >= 0; i = t->n[i].parent) stack[sp++] = i;
    int low = 0;
    while (--sp >= 0) {
        TagNode* nd = &t->n[stack[sp]];
        if (low > nd->low) nd->low = low;
        else low = nd->low;
        while (low < threshold) {
            if (low >= nd->value) {
                if (!nd->known) {
                    bio_put(b, 1);
                    nd->known = true;
                }
                break;
            }
            bio_put(b, 0);
            low++;
        }
        nd->low = low;
    }
}

static void put_passes(Bio* b, int n) {
    if (n == 1) bio_put(b, 0);
    else if (n == 2) bio_bits(b, 2, 2);
    else if (n <= 5) bio_bits(b, 0xC | (uint32_t)(n - 3), 4);
    else if (n <= 36) bio_bits(b, 0x1E0 | (uint32_t)(n - 6), 9);
    else bio_bits(b, 0xFF80 | (uint32_t)(n - 37), 16);
}

static int floorlog2(int v) {
    int l = 0;
    while (v > 1) {
        v >>= 1;
        l++;
    }
    return l;
}

// --- Wavelet ------------------------------------------------------------------------------------------------------------
static void fwd53(int32_t* x, int n, int32_t* tmp) {
    if (n < 2) return;
    int nl = (n + 1) / 2, nh = n / 2;
    for (int i = 0; i < nh; i++) {
        int32_t right = 2 * i + 2 < n ? x[2 * i + 2] : x[2 * i];
        tmp[nl + i] = x[2 * i + 1] - ((x[2 * i] + right) >> 1);
    }
    for (int i = 0; i < nl; i++) {
        int32_t dl = tmp[nl + (i > 0 ? i - 1 : 0)], dr = tmp[nl + (i < nh ? i : nh - 1)];
        tmp[i] = x[2 * i] + ((dl + dr + 2) >> 2);
    }
    memcpy(x, tmp, sizeof(int32_t) * (size_t)n);
}

static void dwt2d(int32_t* d, int w, int h, int levels, int32_t* tmp, int32_t* col) {
    int lw = w, lh = h;
    for (int l = 0; l < levels; l++) {
        for (int x = 0; x < lw; x++) { // columns first, then rows (the decoder undoes rows then columns)
            for (int y = 0; y < lh; y++) col[y] = d[(size_t)y * w + x];
            fwd53(col, lh, tmp);
            for (int y = 0; y < lh; y++) d[(size_t)y * w + x] = col[y];
        }
        for (int y = 0; y < lh; y++) fwd53(d + (size_t)y * w, lw, tmp);
        lw = (lw + 1) / 2;
        lh = (lh + 1) / 2;
    }
}

// --- Codestream -----------------------------------------------------------------------------------------------------------
typedef struct Band {
    int x0, y0, w, h, orient, gain;
} Band;

typedef struct CodedBlock {
    uint8_t* data;
    size_t len;
    int passes, zero_bp;
} CodedBlock;

static void mk(OBuf* b, int marker) { ob_u16be(b, marker); }

static bool codestream(OBuf* out, const OutImage* im, const OutputSettings* o, char* err, size_t cap) {
    int w = im->w, h = im->h;
    int comps = imo_comps(o->color_mode);
    int depth = o->color_depth == 16 ? 16 : o->color_depth == 12 ? 12 : 8;
    float* s = imo_samples(im, comps, false);
    size_t n = (size_t)w * h;
    int32_t* plane = s ? malloc(n * comps * sizeof(int32_t)) : NULL;
    if (!plane) {
        free(s);
        return false;
    }
    int maxv = (1 << depth) - 1, shift = 1 << (depth - 1);
    for (size_t i = 0; i < n; i++)
        for (int c = 0; c < comps; c++) {
            float v = s[i * comps + c];
            int q = v <= 0.0f ? 0 : v >= 1.0f ? maxv : (int)(v * maxv + 0.5f);
            plane[c * n + i] = q - shift; // DC level shift
        }
    free(s);
    bool mct = comps >= 3;
    if (mct) // reversible color transform
        for (size_t i = 0; i < n; i++) {
            int32_t r = plane[i], g = plane[n + i], bl = plane[2 * n + i];
            plane[i] = (r + 2 * g + bl) >> 2;
            plane[n + i] = bl - g;
            plane[2 * n + i] = r - g;
        }
    int levels = 0;
    while (levels < 5 && ((w >> (levels + 1)) >= 1) && ((h >> (levels + 1)) >= 1)) levels++;
    int32_t* tmp = malloc(sizeof(int32_t) * (size_t)(w > h ? w : h));
    int32_t* col = malloc(sizeof(int32_t) * (size_t)(w > h ? w : h));
    for (int c = 0; c < comps; c++) dwt2d(plane + c * n, w, h, levels, tmp, col);
    free(tmp);
    free(col);
    // bands per resolution: r 0 = the last LL, r k = HL, LH, HH of level levels - k + 1
    int nb = 1 + 3 * levels;
    Band* bands = malloc(sizeof(Band) * nb);
    {
        int lw[8], lh[8];
        lw[0] = w;
        lh[0] = h;
        for (int l = 1; l <= levels; l++) {
            lw[l] = (lw[l - 1] + 1) / 2;
            lh[l] = (lh[l - 1] + 1) / 2;
        }
        bands[0] = (Band){ 0, 0, lw[levels], lh[levels], 0, 0 };
        for (int r = 1; r <= levels; r++) {
            int l = levels - r + 1, pw = lw[l - 1], ph = lh[l - 1], low_w = lw[l], low_h = lh[l];
            bands[1 + (r - 1) * 3 + 0] = (Band){ low_w, 0, pw - low_w, low_h, 1, 1 };
            bands[1 + (r - 1) * 3 + 1] = (Band){ 0, low_h, low_w, ph - low_h, 2, 1 };
            bands[1 + (r - 1) * 3 + 2] = (Band){ low_w, low_h, pw - low_w, ph - low_h, 3, 2 };
        }
    }
    // guard bits: enough for the largest coefficient of any band (2, the usual value, nearly always)
    int guard = 2;
    for (int c = 0; c < comps; c++)
        for (int bi = 0; bi < nb; bi++) {
            const Band* bd = &bands[bi];
            uint32_t mx = 0;
            for (int y = 0; y < bd->h; y++)
                for (int x = 0; x < bd->w; x++) {
                    int32_t v = plane[c * n + (size_t)(bd->y0 + y) * w + bd->x0 + x];
                    uint32_t a = (uint32_t)(v < 0 ? -v : v);
                    if (a > mx) mx = a;
                }
            int bits = 0;
            while (mx >> bits) bits++;
            int need = bits - (depth + bd->gain) + 1;
            if (need > guard) guard = need;
        }
    if (guard > 7) {
        free(plane);
        free(bands);
        if (err && cap) snprintf(err, cap, "%s", N_("JPEG 2000: coeficientes fora do intervalo"));
        return false;
    }
    int drop = o->quality >= 100 ? 0 : (100 - o->quality + 9) / 10; // bit planes left out below 100
    // tier-1 on every code block
    typedef struct BandBlocks {
        int bw, bh; // blocks across / down
        CodedBlock* cb;
    } BandBlocks;
    BandBlocks* bb = calloc((size_t)comps * nb, sizeof(BandBlocks));
    Mqc mq = { 0 };
    mq.cap = 64 * 64 * 8 + 1024;
    mq.buf = malloc(mq.cap);
    uint32_t* mag = malloc(sizeof(uint32_t) * 64 * 64);
    uint8_t* flags = malloc(66 * 66);
    bool ok = bb && mq.buf && mag && flags;
    for (int c = 0; c < comps && ok; c++)
        for (int bi = 0; bi < nb && ok; bi++) {
            const Band* bd = &bands[bi];
            BandBlocks* b = &bb[c * nb + bi];
            b->bw = (bd->w + 63) / 64;
            b->bh = (bd->h + 63) / 64;
            if (bd->w <= 0 || bd->h <= 0) b->bw = b->bh = 0;
            b->cb = calloc((size_t)(b->bw * b->bh) + 1, sizeof(CodedBlock));
            if (!b->cb) {
                ok = false;
                break;
            }
            int mb = guard + depth + bd->gain - 1; // magnitude bit planes of the band
            for (int by = 0; by < b->bh && ok; by++)
                for (int bx = 0; bx < b->bw && ok; bx++) {
                    Blk k;
                    k.w = bd->w - bx * 64 < 64 ? bd->w - bx * 64 : 64;
                    k.h = bd->h - by * 64 < 64 ? bd->h - by * 64 : 64;
                    k.orient = bd->orient;
                    k.mag = mag;
                    k.f = flags;
                    memset(flags, 0, (size_t)(k.w + 2) * (k.h + 2));
                    uint32_t mx = 0;
                    for (int y = 0; y < k.h; y++)
                        for (int x = 0; x < k.w; x++) {
                            int32_t v = plane[c * n + (size_t)(bd->y0 + by * 64 + y) * w + bd->x0 + bx * 64 + x];
                            uint32_t a = (uint32_t)(v < 0 ? -v : v);
                            mag[y * k.w + x] = a;
                            if (v < 0) FL(&k, x, y) |= F_NEG;
                            if (a > mx) mx = a;
                        }
                    int numbps = 0;
                    while (mx >> numbps) numbps++;
                    CodedBlock* cb = &b->cb[by * b->bw + bx];
                    cb->zero_bp = mb - numbps;
                    int stop = drop < numbps ? drop : numbps;
                    if (numbps == 0 || stop >= numbps) continue; // not included
                    size_t len = 0;
                    cb->passes = t1_encode(&mq, &k, numbps, stop, &len);
                    if (mq.fail) ok = false;
                    cb->data = malloc(len ? len : 1);
                    if (!cb->data) ok = false;
                    else memcpy(cb->data, mq.buf + 1, len);
                    cb->len = len;
                }
        }
    free(mag);
    free(flags);
    free(mq.buf);
    free(plane);
    // main header
    mk(out, 0xFF4F); // SOC
    mk(out, 0xFF51); // SIZ
    ob_u16be(out, 38 + 3 * comps);
    ob_u16be(out, 0); // Rsiz
    ob_u32be(out, (uint32_t)w);
    ob_u32be(out, (uint32_t)h);
    ob_u32be(out, 0);
    ob_u32be(out, 0);
    ob_u32be(out, (uint32_t)w); // one tile
    ob_u32be(out, (uint32_t)h);
    ob_u32be(out, 0);
    ob_u32be(out, 0);
    ob_u16be(out, comps);
    for (int c = 0; c < comps; c++) {
        ob_u8(out, depth - 1); // unsigned
        ob_u8(out, 1);
        ob_u8(out, 1);
    }
    mk(out, 0xFF52); // COD
    ob_u16be(out, 12);
    ob_u8(out, 0);         // default precincts, no SOP/EPH
    ob_u8(out, 0);         // LRCP
    ob_u16be(out, 1);      // one layer
    ob_u8(out, mct ? 1 : 0);
    ob_u8(out, levels);
    ob_u8(out, 4); // 64 x 64 code blocks
    ob_u8(out, 4);
    ob_u8(out, 0); // code block style
    ob_u8(out, 1); // 5/3 reversible
    mk(out, 0xFF5C); // QCD: no quantization, the exponent of each band
    ob_u16be(out, 3 + nb);
    ob_u8(out, guard << 5);
    for (int bi = 0; bi < nb; bi++) ob_u8(out, (depth + bands[bi].gain) << 3);
    static const char com[] = "Tlender";
    mk(out, 0xFF64);
    ob_u16be(out, 4 + (int)strlen(com));
    ob_u16be(out, 1);
    ob_put(out, com, strlen(com));
    // the tile: packets in LRCP order (one layer; one precinct per resolution)
    size_t sot = out->n;
    mk(out, 0xFF90);
    ob_u16be(out, 10);
    ob_u16be(out, 0);
    ob_u32be(out, 0); // Psot, patched below
    ob_u8(out, 0);
    ob_u8(out, 1);
    mk(out, 0xFF93); // SOD
    for (int r = 0; r <= levels && ok; r++)
        for (int c = 0; c < comps && ok; c++) {
            int b0 = r == 0 ? 0 : 1 + (r - 1) * 3, b1 = r == 0 ? 1 : b0 + 3;
            bool any = false;
            for (int bi = b0; bi < b1; bi++) {
                const BandBlocks* b = &bb[c * nb + bi];
                for (int k = 0; k < b->bw * b->bh; k++) any |= b->cb[k].passes > 0;
            }
            Bio bio = { out, 0, 8 };
            if (!any) {
                bio_put(&bio, 0); // empty packet
                bio_flush(&bio);
                continue;
            }
            bio_put(&bio, 1);
            for (int bi = b0; bi < b1; bi++) {
                const BandBlocks* b = &bb[c * nb + bi];
                if (b->bw * b->bh == 0) continue;
                TagTree incl, imsb;
                if (!tag_init(&incl, b->bw, b->bh) || !tag_init(&imsb, b->bw, b->bh)) {
                    ok = false;
                    break;
                }
                for (int k = 0; k < b->bw * b->bh; k++) {
                    if (b->cb[k].passes > 0) tag_set(&incl, k, 0);
                    tag_set(&imsb, k, b->cb[k].zero_bp);
                }
                for (int k = 0; k < b->bw * b->bh; k++) {
                    const CodedBlock* cb = &b->cb[k];
                    tag_encode(&incl, &bio, k, 1);
                    if (!cb->passes) continue;
                    tag_encode(&imsb, &bio, k, 999);
                    put_passes(&bio, cb->passes);
                    int lblock = 3, need = 0;
                    while (cb->len >> need) need++;
                    int bits = lblock + floorlog2(cb->passes);
                    while (bits < need) {
                        bio_put(&bio, 1);
                        lblock++;
                        bits++;
                    }
                    bio_put(&bio, 0);
                    bio_bits(&bio, (uint32_t)cb->len, bits);
                }
                free(incl.n);
                free(imsb.n);
            }
            bio_flush(&bio);
            for (int bi = b0; bi < b1; bi++) { // the bodies, in the same order
                const BandBlocks* b = &bb[c * nb + bi];
                for (int k = 0; k < b->bw * b->bh; k++)
                    if (b->cb[k].passes) ob_put(out, b->cb[k].data, b->cb[k].len);
            }
        }
    uint32_t psot = (uint32_t)(out->n - sot);
    if (!out->fail) {
        out->p[sot + 6] = (uint8_t)(psot >> 24);
        out->p[sot + 7] = (uint8_t)(psot >> 16);
        out->p[sot + 8] = (uint8_t)(psot >> 8);
        out->p[sot + 9] = (uint8_t)psot;
    }
    mk(out, 0xFFD9); // EOC
    for (int i = 0; bb && i < comps * nb; i++) {
        if (!bb[i].cb) continue;
        for (int k = 0; k < bb[i].bw * bb[i].bh; k++) free(bb[i].cb[k].data);
        free(bb[i].cb);
    }
    free(bb);
    free(bands);
    return ok;
}

static void box(OBuf* b, const char* type, const uint8_t* d, size_t n) {
    ob_u32be(b, (uint32_t)(8 + n));
    ob_put(b, type, 4);
    ob_put(b, d, n);
}

bool imo_jp2(OBuf* b, const OutImage* im, const OutputSettings* o, char* err, size_t cap) {
    OBuf cs = { 0 };
    if (!codestream(&cs, im, o, err, cap) || cs.fail) {
        free(cs.p);
        return false;
    }
    if (o->jpeg2k_codec == JP2_J2K) {
        ob_put(b, cs.p, cs.n);
        free(cs.p);
        return true;
    }
    int comps = imo_comps(o->color_mode), depth = o->color_depth == 16 ? 16 : o->color_depth == 12 ? 12 : 8;
    static const uint8_t sig[12] = { 0, 0, 0, 12, 'j', 'P', ' ', ' ', 0x0D, 0x0A, 0x87, 0x0A };
    ob_put(b, sig, 12);
    static const uint8_t ftyp[12] = { 'j', 'p', '2', ' ', 0, 0, 0, 0, 'j', 'p', '2', ' ' };
    box(b, "ftyp", ftyp, 12);
    OBuf hdr = { 0 };
    uint8_t ihdr[14] = { (uint8_t)(im->h >> 24), (uint8_t)(im->h >> 16), (uint8_t)(im->h >> 8), (uint8_t)im->h,
                         (uint8_t)(im->w >> 24), (uint8_t)(im->w >> 16), (uint8_t)(im->w >> 8), (uint8_t)im->w,
                         0, (uint8_t)comps, (uint8_t)(depth - 1), 7, 0, 0 };
    box(&hdr, "ihdr", ihdr, 14);
    uint8_t colr[7] = { 1, 0, 0, 0, 0, 0, (uint8_t)(comps >= 3 ? 16 : 17) }; // sRGB / greyscale
    box(&hdr, "colr", colr, 7);
    if (comps == 4) { // channel 3 is the (unassociated) opacity of the whole image
        static const uint8_t cdef[26] = { 0, 4, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 2,
                                          0, 2, 0, 0, 0, 3, 0, 3, 0, 1, 0, 0 };
        box(&hdr, "cdef", cdef, 26);
    }
    box(b, "jp2h", hdr.p, hdr.n);
    free(hdr.p);
    box(b, "jp2c", cs.p, cs.n);
    free(cs.p);
    return true;
}

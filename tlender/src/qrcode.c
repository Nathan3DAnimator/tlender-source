// QR code encoder (qrcode.h). Follows ISO/IEC 18004:2015: byte mode, Reed-Solomon over GF(256) with the polynomial
// 0x11D, blocks interleaved, function patterns (finders, separators, timing, alignment, format and version info), the
// codewords placed in the zig-zag of two columns, and the mask with the lowest penalty (rules N1..N4).
#include "qrcode.h"

#include <limits.h>
#include <stdlib.h>
#include <string.h>

// Error correction codewords per block and number of blocks, [level][version] (version 0 unused), from the standard's
// table 9.
static const int8_t k_ecc_per_block[4][QR_MAX_VERSION + 1] = {
    { -1, 7, 10, 15, 20, 26, 18, 20, 24, 30, 18 },  // L
    { -1, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26 }, // M
    { -1, 13, 22, 18, 26, 18, 24, 18, 22, 20, 24 }, // Q
    { -1, 17, 28, 22, 16, 22, 28, 26, 26, 24, 28 }, // H
};
static const int8_t k_blocks[4][QR_MAX_VERSION + 1] = {
    { -1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 4 },
    { -1, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5 },
    { -1, 1, 1, 2, 2, 4, 4, 6, 6, 8, 8 },
    { -1, 1, 1, 2, 4, 4, 4, 5, 6, 8, 8 },
};

int qr_ecc_per_block(int version, int ecc) { return k_ecc_per_block[ecc][version]; }
int qr_block_count(int version, int ecc) { return k_blocks[ecc][version]; }

// Modules that carry data (codewords and remainder bits) in a version.
static int raw_data_modules(int ver) {
    int r = (16 * ver + 128) * ver + 64;
    if (ver >= 2) {
        int na = ver / 7 + 2;
        r -= (25 * na - 10) * na - 55;
        if (ver >= 7) r -= 36;
    }
    return r;
}

int qr_data_codewords(int version, int ecc) {
    return raw_data_modules(version) / 8 - k_ecc_per_block[ecc][version] * k_blocks[ecc][version];
}

static uint8_t gf_mul(uint8_t x, uint8_t y) {
    int z = 0;
    for (int i = 7; i >= 0; i--) {
        z = (z << 1) ^ ((z >> 7) * 0x11D);
        z ^= ((y >> i) & 1) * x;
    }
    return (uint8_t)z;
}

// The generator polynomial of degree n (coefficients from the highest power, the leading 1 left out).
static void rs_divisor(int n, uint8_t* out) {
    memset(out, 0, (size_t)n);
    out[n - 1] = 1;
    uint8_t root = 1;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++) {
            out[j] = gf_mul(out[j], root);
            if (j + 1 < n) out[j] ^= out[j + 1];
        }
        root = gf_mul(root, 0x02);
    }
}

static void rs_remainder(const uint8_t* data, int len, const uint8_t* div, int n, uint8_t* out) {
    memset(out, 0, (size_t)n);
    for (int i = 0; i < len; i++) {
        uint8_t f = data[i] ^ out[0];
        memmove(out, out + 1, (size_t)(n - 1));
        out[n - 1] = 0;
        for (int k = 0; k < n; k++) out[k] ^= gf_mul(div[k], f);
    }
}

int qr_format_bits(int ecc, int mask) {
    static const int level_bits[4] = { 1, 0, 3, 2 }; // L M Q H as the standard numbers them
    int data = level_bits[ecc] << 3 | mask;
    int rem = data;
    for (int i = 0; i < 10; i++) rem = (rem << 1) ^ ((rem >> 9) * 0x537);
    return (data << 10 | rem) ^ 0x5412;
}

typedef struct Grid {
    int size;
    uint8_t* m;
    uint8_t fn[QR_MAX_SIZE * QR_MAX_SIZE]; // function modules (not data, not masked)
} Grid;

static void set_fn(Grid* g, int x, int y, bool dark) {
    if (x < 0 || y < 0 || x >= g->size || y >= g->size) return;
    g->m[y * g->size + x] = dark;
    g->fn[y * g->size + x] = 1;
}

static void draw_finder(Grid* g, int cx, int cy) {
    for (int dy = -4; dy <= 4; dy++)
        for (int dx = -4; dx <= 4; dx++) {
            int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, d = ax > ay ? ax : ay;
            set_fn(g, cx + dx, cy + dy, d != 2 && d != 4);
        }
}

static void draw_format(Grid* g, int ecc, int mask) {
    int bits = qr_format_bits(ecc, mask), n = g->size;
    for (int i = 0; i <= 5; i++) set_fn(g, 8, i, (bits >> i) & 1);
    set_fn(g, 8, 7, (bits >> 6) & 1);
    set_fn(g, 8, 8, (bits >> 7) & 1);
    set_fn(g, 7, 8, (bits >> 8) & 1);
    for (int i = 9; i < 15; i++) set_fn(g, 14 - i, 8, (bits >> i) & 1);
    for (int i = 0; i < 8; i++) set_fn(g, n - 1 - i, 8, (bits >> i) & 1);
    for (int i = 8; i < 15; i++) set_fn(g, 8, n - 15 + i, (bits >> i) & 1);
    set_fn(g, 8, n - 8, true); // the dark module
}

static void draw_functions(Grid* g, int ver) {
    int n = g->size;
    for (int i = 0; i < n; i++) {
        set_fn(g, 6, i, i % 2 == 0);
        set_fn(g, i, 6, i % 2 == 0);
    }
    draw_finder(g, 3, 3);
    draw_finder(g, n - 4, 3);
    draw_finder(g, 3, n - 4);
    if (ver >= 2) { // alignment patterns
        int na = ver / 7 + 2, pos[8];
        int step = (ver * 4 + na * 2 + 1) / (na * 2 - 2) * 2;
        pos[0] = 6;
        for (int i = na - 1, p = n - 7; i >= 1; i--, p -= step) pos[i] = p;
        for (int i = 0; i < na; i++)
            for (int j = 0; j < na; j++) {
                if ((i == 0 && j == 0) || (i == 0 && j == na - 1) || (i == na - 1 && j == 0)) continue;
                for (int dy = -2; dy <= 2; dy++)
                    for (int dx = -2; dx <= 2; dx++) {
                        int ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy;
                        set_fn(g, pos[i] + dx, pos[j] + dy, (ax > ay ? ax : ay) != 1);
                    }
            }
    }
    draw_format(g, 0, 0); // reserved now, written for real with the mask
    if (ver >= 7) {
        int rem = ver;
        for (int i = 0; i < 12; i++) rem = (rem << 1) ^ ((rem >> 11) * 0x1F25);
        long bits = (long)ver << 12 | rem;
        for (int i = 0; i < 18; i++) {
            bool b = (bits >> i) & 1;
            int a = n - 11 + i % 3, c = i / 3;
            set_fn(g, a, c, b);
            set_fn(g, c, a, b);
        }
    }
}

static void place_codewords(Grid* g, const uint8_t* cw, int count) {
    int n = g->size, i = 0, total = count * 8;
    for (int right = n - 1; right >= 1; right -= 2) {
        if (right == 6) right = 5;
        for (int v = 0; v < n; v++)
            for (int j = 0; j < 2; j++) {
                int x = right - j;
                bool up = ((right + 1) & 2) == 0;
                int y = up ? n - 1 - v : v;
                if (g->fn[y * n + x]) continue;
                if (i < total) g->m[y * n + x] = (cw[i >> 3] >> (7 - (i & 7))) & 1;
                else g->m[y * n + x] = 0; // remainder bits
                i++;
            }
    }
}

static bool mask_bit(int mask, int x, int y) {
    switch (mask) {
    case 0: return (x + y) % 2 == 0;
    case 1: return y % 2 == 0;
    case 2: return x % 3 == 0;
    case 3: return (x + y) % 3 == 0;
    case 4: return (x / 3 + y / 2) % 2 == 0;
    case 5: return x * y % 2 + x * y % 3 == 0;
    case 6: return (x * y % 2 + x * y % 3) % 2 == 0;
    default: return ((x + y) % 2 + x * y % 3) % 2 == 0;
    }
}

static void apply_mask(Grid* g, int mask) {
    int n = g->size;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++)
            if (!g->fn[y * n + x] && mask_bit(mask, x, y)) g->m[y * n + x] ^= 1;
}

// The standard's penalty (N1: runs of 5+, N2: 2x2 blocks, N3: finder-like 1:1:3:1:1 with 4 light modules on a side,
// N4: the dark proportion away from 50%).
static long penalty(const Grid* g) {
    int n = g->size;
    long p = 0;
    for (int pass = 0; pass < 2; pass++)
        for (int a = 0; a < n; a++) {
            int run = 0, prev = -1;
            for (int b = 0; b < n; b++) {
                int v = pass ? g->m[b * n + a] : g->m[a * n + b];
                if (v == prev) {
                    run++;
                    if (run == 5) p += 3;
                    else if (run > 5) p++;
                } else {
                    run = 1, prev = v;
                }
            }
            static const uint8_t pat[2][11] = { { 1, 0, 1, 1, 1, 0, 1, 0, 0, 0, 0 }, { 0, 0, 0, 0, 1, 0, 1, 1, 1, 0, 1 } };
            for (int b = 0; b + 11 <= n; b++)
                for (int k = 0; k < 2; k++) {
                    int c = 0;
                    while (c < 11 && (pass ? g->m[(b + c) * n + a] : g->m[a * n + b + c]) == pat[k][c]) c++;
                    if (c == 11) p += 40;
                }
        }
    for (int y = 0; y + 1 < n; y++)
        for (int x = 0; x + 1 < n; x++) {
            int v = g->m[y * n + x];
            if (v == g->m[y * n + x + 1] && v == g->m[(y + 1) * n + x] && v == g->m[(y + 1) * n + x + 1]) p += 3;
        }
    long dark = 0;
    for (int i = 0; i < n * n; i++) dark += g->m[i];
    long total = (long)n * n;
    long k = 0;
    while (labs(dark * 20 - total * 10) > (k + 1) * total) k++;
    p += k * 10;
    return p;
}

bool qr_encode(const uint8_t* data, size_t len, int min_ecc, QrCode* out) {
    if (!out || (!data && len)) return false;
    if (min_ecc < 0 || min_ecc > 3) min_ecc = QR_ECC_MEDIUM;
    int ver = 0;
    for (int v = 1; v <= QR_MAX_VERSION && !ver; v++) {
        int bits = 4 + (v <= 9 ? 8 : 16) + (int)len * 8;
        if (bits <= qr_data_codewords(v, min_ecc) * 8) ver = v;
    }
    if (!ver) return false;
    int ecc = min_ecc, cc_bits = ver <= 9 ? 8 : 16;
    int need = 4 + cc_bits + (int)len * 8;
    for (int e = QR_ECC_HIGH; e > ecc; e--)
        if (need <= qr_data_codewords(ver, e) * 8) {
            ecc = e;
            break;
        }
    // the data codewords
    int dcw = qr_data_codewords(ver, ecc);
    uint8_t buf[512];
    memset(buf, 0, sizeof buf);
    int bit = 0;
#define PUT(val, nb)                                                                                                   \
    do {                                                                                                               \
        for (int q_ = (nb) - 1; q_ >= 0; q_--, bit++)                                                                  \
            if (((val) >> q_) & 1) buf[bit >> 3] |= (uint8_t)(0x80 >> (bit & 7));                                     \
    } while (0)
    PUT(4, 4); // byte mode
    PUT((int)len, cc_bits);
    for (size_t i = 0; i < len; i++) PUT(data[i], 8);
    int cap = dcw * 8, term = cap - bit < 4 ? cap - bit : 4;
    bit += term;
    bit = (bit + 7) & ~7;
    for (int pad = 0xEC; bit < cap; pad ^= 0xEC ^ 0x11) PUT(pad, 8);
#undef PUT
    // blocks, error correction, interleaving
    int nb = k_blocks[ecc][ver], eb = k_ecc_per_block[ecc][ver];
    int raw = raw_data_modules(ver) / 8;
    int nshort = nb - raw % nb, short_len = raw / nb;
    uint8_t div[32], blocks[8][160];
    rs_divisor(eb, div);
    for (int i = 0, k = 0; i < nb; i++) {
        int dl = short_len - eb + (i < nshort ? 0 : 1);
        uint8_t* b = blocks[i];
        memset(b, 0, sizeof blocks[i]);
        memcpy(b, buf + k, (size_t)dl);
        k += dl;
        uint8_t ecw[32];
        rs_remainder(b, dl, div, eb, ecw);
        // a short block gets a gap where the long blocks have their last data codeword
        int dpos = short_len - eb + 1;
        memcpy(b + dpos, ecw, (size_t)eb);
    }
    uint8_t cw[512];
    int cn = 0;
    for (int i = 0; i <= short_len; i++)
        for (int j = 0; j < nb; j++)
            if (i != short_len - eb || j >= nshort) cw[cn++] = blocks[j][i];
    // the matrix
    memset(out, 0, sizeof *out);
    out->version = ver, out->size = 17 + 4 * ver, out->ecc = ecc;
    Grid g;
    memset(&g, 0, sizeof g);
    g.size = out->size;
    g.m = out->m;
    draw_functions(&g, ver);
    place_codewords(&g, cw, cn);
    long best = LONG_MAX;
    int best_mask = 0;
    for (int m = 0; m < 8; m++) {
        apply_mask(&g, m);
        draw_format(&g, ecc, m);
        long p = penalty(&g);
        if (p < best) best = p, best_mask = m;
        apply_mask(&g, m); // XOR again: undone
    }
    apply_mask(&g, best_mask);
    draw_format(&g, ecc, best_mask);
    out->mask = best_mask;
    return true;
}

bool qr_encode_text(const char* text, int min_ecc, QrCode* out) {
    return text && qr_encode((const uint8_t*)text, strlen(text), min_ecc, out);
}

bool qr_module(const QrCode* q, int x, int y) {
    return q && x >= 0 && y >= 0 && x < q->size && y < q->size && q->m[y * q->size + x];
}

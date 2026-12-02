#include "image.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image_hdr.h"
#include "image_read.h"
#include "platform.h"
#include "video_in.h"

static uint32_t crc_table[256];

static void crc_init(void) {
    static int done = 0;
    if (done) return;
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        crc_table[n] = c;
    }
    done = 1;
}

static uint32_t crc_update(uint32_t crc, const uint8_t* buf, size_t len) {
    for (size_t i = 0; i < len; i++) crc = crc_table[(crc ^ buf[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

static void put_u32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

// Writes one chunk: length, type, data, CRC(type + data).
static bool write_chunk(FILE* f, const char type[4], const uint8_t* data, uint32_t len) {
    uint8_t hdr[8];
    put_u32(hdr, len);
    memcpy(hdr + 4, type, 4);
    uint32_t crc = crc_update(0xFFFFFFFFu, (const uint8_t*)type, 4);
    if (len) crc = crc_update(crc, data, len);
    crc ^= 0xFFFFFFFFu;
    uint8_t tail[4];
    put_u32(tail, crc);
    return fwrite(hdr, 1, 8, f) == 8 && (len == 0 || fwrite(data, 1, len, f) == len) && fwrite(tail, 1, 4, f) == 4;
}

bool png_write_rgba(const char* path_utf8, const uint8_t* rgba, int width, int height) {
    if (width <= 0 || height <= 0) return false;
    crc_init();
    size_t row = (size_t)width * 4 + 1; // filter byte + pixels
    size_t raw_len = row * (size_t)height;
    // zlib stream of stored blocks: 2 header bytes, 5 bytes per 65535-byte block, Adler-32.
    size_t blocks = (raw_len + 65534) / 65535;
    size_t z_len = 2 + raw_len + blocks * 5 + 4;
    if (z_len > 0xFFFFFFFFu) return false;
    uint8_t* z = malloc(z_len);
    if (!z) return false;

    size_t zp = 0;
    z[zp++] = 0x78; // deflate, 32K window
    z[zp++] = 0x01; // no compression preset; (0x78 * 256 + 0x01) % 31 == 0
    uint32_t a = 1, b = 0;
    size_t written = 0, y = 0, x_in_row = 0;
    while (written < raw_len) {
        size_t n = raw_len - written > 65535 ? 65535 : raw_len - written;
        z[zp++] = (written + n == raw_len) ? 1 : 0; // BFINAL on the last block, BTYPE=00 (stored)
        z[zp++] = (uint8_t)(n & 0xFF);
        z[zp++] = (uint8_t)(n >> 8);
        z[zp++] = (uint8_t)(~n & 0xFF);
        z[zp++] = (uint8_t)((~n >> 8) & 0xFF);
        for (size_t i = 0; i < n; i++) {
            uint8_t v = x_in_row == 0 ? 0 : rgba[y * (size_t)width * 4 + (x_in_row - 1)];
            z[zp++] = v;
            a = (a + v) % 65521;
            b = (b + a) % 65521;
            if (++x_in_row == row) {
                x_in_row = 0;
                y++;
            }
        }
        written += n;
    }
    put_u32(z + zp, (b << 16) | a);
    zp += 4;

    FILE* f = tl_fopen(path_utf8, "wb");
    if (!f) {
        free(z);
        return false;
    }
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    uint8_t ihdr[13];
    put_u32(ihdr, (uint32_t)width);
    put_u32(ihdr + 4, (uint32_t)height);
    ihdr[8] = 8;  // bit depth
    ihdr[9] = 6;  // RGBA
    ihdr[10] = 0; // deflate
    ihdr[11] = 0; // adaptive filtering
    ihdr[12] = 0; // no interlace
    // sRGB chunk: the pixels are already display-encoded.
    uint8_t srgb = 0;
    bool ok = fwrite(sig, 1, 8, f) == 8 && write_chunk(f, "IHDR", ihdr, 13) && write_chunk(f, "sRGB", &srgb, 1) &&
              write_chunk(f, "IDAT", z, (uint32_t)zp) && write_chunk(f, "IEND", NULL, 0);
    if (fclose(f) != 0) ok = false;
    free(z);
    return ok;
}

// ---------------------------------------------------------------------------
// Inflate (RFC 1951): stored, fixed and dynamic Huffman blocks
// ---------------------------------------------------------------------------

#define HUFF_FAST_BITS 9

// Canonical Huffman code. Codes up to HUFF_FAST_BITS long are decoded with one table lookup;
// longer ones by comparing the bit-reversed input against the largest code of each length.
typedef struct Huffman {
    uint16_t fast[1 << HUFF_FAST_BITS]; // (length << 9) | symbol, 0 = not a short code
    uint16_t first_code[16];
    uint16_t first_symbol[16];
    uint32_t max_code[17]; // first code of the next length, left-aligned to 16 bits
    uint8_t size[288];
    uint16_t value[288];
} Huffman;

typedef struct Inflate {
    const uint8_t* in;
    size_t in_len, in_pos;
    uint64_t bits;
    int nbits;
    size_t overread; // zero bytes fed after the end of the input
    uint8_t* out;
    size_t out_len, out_cap;
} Inflate;

static inline int bit_reverse(int v, int n) {
    v = ((v & 0xAAAA) >> 1) | ((v & 0x5555) << 1);
    v = ((v & 0xCCCC) >> 2) | ((v & 0x3333) << 2);
    v = ((v & 0xF0F0) >> 4) | ((v & 0x0F0F) << 4);
    v = ((v & 0xFF00) >> 8) | ((v & 0x00FF) << 8);
    return v >> (16 - n);
}

static bool huff_build(Huffman* h, const uint8_t* lengths, int n) {
    int count[17] = { 0 }, next[16];
    memset(h->fast, 0, sizeof h->fast);
    for (int i = 0; i < n; i++) count[lengths[i]]++;
    count[0] = 0;
    int code = 0, k = 0;
    for (int len = 1; len < 16; len++) {
        next[len] = code;
        h->first_code[len] = (uint16_t)code;
        h->first_symbol[len] = (uint16_t)k;
        code += count[len];
        if (count[len] && code - 1 >= (1 << len)) return false; // oversubscribed
        h->max_code[len] = (uint32_t)code << (16 - len);
        code <<= 1;
        k += count[len];
    }
    h->max_code[16] = 0x10000;
    for (int i = 0; i < n; i++) {
        int len = lengths[i];
        if (!len) continue;
        int c = next[len] - h->first_code[len] + h->first_symbol[len];
        h->size[c] = (uint8_t)len;
        h->value[c] = (uint16_t)i;
        if (len <= HUFF_FAST_BITS)
            for (int j = bit_reverse(next[len], len); j < (1 << HUFF_FAST_BITS); j += 1 << len)
                h->fast[j] = (uint16_t)((len << 9) | i);
        next[len]++;
    }
    return true;
}

static inline void inf_refill(Inflate* z) {
    while (z->nbits <= 56) {
        uint64_t b = 0;
        if (z->in_pos < z->in_len) b = z->in[z->in_pos++];
        else z->overread++;
        z->bits |= b << z->nbits;
        z->nbits += 8;
    }
}

static inline uint32_t inf_bits(Inflate* z, int n) {
    if (z->nbits < n) inf_refill(z);
    uint32_t v = (uint32_t)(z->bits & ((1ull << n) - 1));
    z->bits >>= n;
    z->nbits -= n;
    return v;
}

static int huff_decode(Inflate* z, const Huffman* h) {
    if (z->nbits < 16) inf_refill(z);
    int f = h->fast[z->bits & ((1 << HUFF_FAST_BITS) - 1)];
    if (f) {
        int len = f >> 9;
        z->bits >>= len;
        z->nbits -= len;
        return f & 511;
    }
    int k = bit_reverse((int)(z->bits & 0xFFFF), 16), len;
    for (len = HUFF_FAST_BITS + 1; len < 16; len++)
        if ((uint32_t)k < h->max_code[len]) break;
    if (len >= 16) return -1;
    int c = (k >> (16 - len)) - h->first_code[len] + h->first_symbol[len];
    if (c < 0 || c >= 288 || h->size[c] != len) return -1;
    z->bits >>= len;
    z->nbits -= len;
    return h->value[c];
}

static const uint16_t LEN_BASE[29] = { 3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                       31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258 };
static const uint8_t LEN_EXTRA[29] = { 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0 };
static const uint16_t DIST_BASE[30] = { 1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                        193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577 };
static const uint8_t DIST_EXTRA[30] = { 0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13 };

static bool inflate_codes(Inflate* z, const Huffman* lit, const Huffman* dist) {
    for (;;) {
        int sym = huff_decode(z, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (z->out_len >= z->out_cap) return false;
            z->out[z->out_len++] = (uint8_t)sym;
            continue;
        }
        if (sym == 256) return true;
        sym -= 257;
        if (sym >= 29) return false;
        size_t len = LEN_BASE[sym] + inf_bits(z, LEN_EXTRA[sym]);
        int ds = huff_decode(z, dist);
        if (ds < 0 || ds >= 30) return false;
        size_t d = DIST_BASE[ds] + inf_bits(z, DIST_EXTRA[ds]);
        if (d > z->out_len || len > z->out_cap - z->out_len) return false;
        uint8_t* p = z->out + z->out_len;
        const uint8_t* q = p - d;
        for (size_t i = 0; i < len; i++) p[i] = q[i]; // may overlap: byte by byte
        z->out_len += len;
        if (z->overread > 8) return false;
    }
}

static bool inflate_dynamic(Inflate* z, Huffman* lit, Huffman* dist) {
    static const uint8_t order[19] = { 16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15 };
    int hlit = (int)inf_bits(z, 5) + 257, hdist = (int)inf_bits(z, 5) + 1, hclen = (int)inf_bits(z, 4) + 4;
    uint8_t cl[19] = { 0 }, lengths[288 + 32];
    for (int i = 0; i < hclen; i++) cl[order[i]] = (uint8_t)inf_bits(z, 3);
    Huffman code_len;
    if (!huff_build(&code_len, cl, 19)) return false;
    int n = 0;
    while (n < hlit + hdist) {
        int sym = huff_decode(z, &code_len);
        if (sym < 0) return false;
        if (sym < 16) {
            lengths[n++] = (uint8_t)sym;
            continue;
        }
        int rep, v = 0;
        if (sym == 16) {
            if (n == 0) return false;
            v = lengths[n - 1];
            rep = 3 + (int)inf_bits(z, 2);
        } else if (sym == 17) {
            rep = 3 + (int)inf_bits(z, 3);
        } else {
            rep = 11 + (int)inf_bits(z, 7);
        }
        if (n + rep > hlit + hdist) return false;
        while (rep--) lengths[n++] = (uint8_t)v;
    }
    return huff_build(lit, lengths, hlit) && huff_build(dist, lengths + hlit, hdist);
}

// The fixed Huffman tables of deflate, built once: on the main thread before image_cache_prefetch's threads decode
static Huffman g_fixed_lit, g_fixed_dist;
static bool g_fixed_ready = false;
static void inflate_fixed_init(void) {
    if (g_fixed_ready) return;
    uint8_t l[288];
    for (int i = 0; i < 288; i++) l[i] = i < 144 ? 8 : (i < 256 ? 9 : (i < 280 ? 7 : 8));
    huff_build(&g_fixed_lit, l, 288);
    for (int i = 0; i < 30; i++) l[i] = 5;
    huff_build(&g_fixed_dist, l, 30);
    g_fixed_ready = true;
}

// Inflates a zlib stream into out (exactly out_cap bytes expected).
static bool zlib_inflate(const uint8_t* in, size_t in_len, uint8_t* out, size_t out_cap) {
    if (in_len < 2 || (in[0] & 15) != 8 || ((in[0] << 8) | in[1]) % 31 != 0 || (in[1] & 32)) return false;
    Inflate z;
    memset(&z, 0, sizeof z);
    z.in = in + 2;
    z.in_len = in_len - 2;
    z.out = out;
    z.out_cap = out_cap;
    inflate_fixed_init();
    Huffman* dyn = malloc(sizeof(Huffman) * 2);
    if (!dyn) return false;
    bool ok = true, last = false;
    while (ok && !last) {
        last = inf_bits(&z, 1) != 0;
        int type = (int)inf_bits(&z, 2);
        if (type == 0) { // stored: byte aligned LEN, NLEN, then raw bytes
            inf_bits(&z, z.nbits & 7);
            uint32_t len = inf_bits(&z, 16), nlen = inf_bits(&z, 16);
            if ((len ^ 0xFFFF) != nlen || len > out_cap - z.out_len) {
                ok = false;
                break;
            }
            for (uint32_t i = 0; i < len; i++) { // first from the bit buffer, then straight from the input
                if (z.nbits >= 8) {
                    z.out[z.out_len++] = (uint8_t)inf_bits(&z, 8);
                } else if (z.in_pos < z.in_len) {
                    z.out[z.out_len++] = z.in[z.in_pos++];
                } else {
                    ok = false;
                    break;
                }
            }
        } else if (type == 1) {
            ok = inflate_codes(&z, &g_fixed_lit, &g_fixed_dist);
        } else if (type == 2) {
            ok = inflate_dynamic(&z, &dyn[0], &dyn[1]) && inflate_codes(&z, &dyn[0], &dyn[1]);
        } else {
            ok = false;
        }
        if (z.overread > 8) ok = false;
    }
    free(dyn);
    return ok && z.out_len == out_cap;
}

// ---------------------------------------------------------------------------
// PNG reader
// ---------------------------------------------------------------------------

static uint32_t get_u32(const uint8_t* p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static inline uint8_t paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return (uint8_t)(pa <= pb && pa <= pc ? a : (pb <= pc ? b : c));
}

// Undoes the row filters of one (sub)image in place: rows of 1 filter byte + stride bytes.
static bool unfilter(uint8_t* data, int rows, size_t stride, int bpp) {
    uint8_t* prev = NULL;
    for (int y = 0; y < rows; y++) {
        uint8_t* row = data + (size_t)y * (stride + 1);
        int f = row[0];
        uint8_t* cur = row + 1;
        uint8_t* up = prev ? prev + 1 : NULL;
        switch (f) {
        case 0: break;
        case 1:
            for (size_t i = (size_t)bpp; i < stride; i++) cur[i] = (uint8_t)(cur[i] + cur[i - bpp]);
            break;
        case 2:
            if (up)
                for (size_t i = 0; i < stride; i++) cur[i] = (uint8_t)(cur[i] + up[i]);
            break;
        case 3:
            for (size_t i = 0; i < stride; i++) {
                int a = i >= (size_t)bpp ? cur[i - bpp] : 0, b = up ? up[i] : 0;
                cur[i] = (uint8_t)(cur[i] + ((a + b) >> 1));
            }
            break;
        case 4:
            for (size_t i = 0; i < stride; i++) {
                int a = i >= (size_t)bpp ? cur[i - bpp] : 0, b = up ? up[i] : 0;
                int c = (up && i >= (size_t)bpp) ? up[i - bpp] : 0;
                cur[i] = (uint8_t)(cur[i] + paeth(a, b, c));
            }
            break;
        default: return false;
        }
        prev = row;
    }
    return true;
}

typedef struct PngInfo {
    int w, h, depth, color, channels;
    uint8_t palette[256][4];
    int palette_n;
    bool has_trns;
    uint16_t trns[3]; // gray or RGB key color (raw sample values)
} PngInfo;

// Raw sample c of pixel x in an unfiltered row.
static inline int png_sample(const PngInfo* p, const uint8_t* row, int x, int c) {
    if (p->depth == 8) return row[(size_t)x * p->channels + c];
    if (p->depth == 16) {
        const uint8_t* q = row + ((size_t)x * p->channels + c) * 2;
        return (q[0] << 8) | q[1];
    }
    size_t bit = (size_t)x * p->depth; // depths 1, 2, 4: one channel (gray or palette)
    return (row[bit >> 3] >> (8 - p->depth - (int)(bit & 7))) & ((1 << p->depth) - 1);
}

static inline uint8_t to8(const PngInfo* p, int v) {
    if (p->depth == 16) return (uint8_t)((v * 255 + 32767) / 65535);
    if (p->depth < 8) return (uint8_t)(v * 255 / ((1 << p->depth) - 1));
    return (uint8_t)v;
}

static inline uint16_t to16(const PngInfo* p, int v) {
    if (p->depth == 16) return (uint16_t)v;
    if (p->depth < 8) return (uint16_t)(v * 65535 / ((1 << p->depth) - 1));
    return (uint16_t)(v * 257);
}

// A 16-bit file's row also as 16-bit RGBA (straight alpha), top row first
static void png_store_row16(const PngInfo* p, const uint8_t* row, int pw, uint16_t* out, int y, int x0, int dx) {
    for (int i = 0; i < pw; i++) {
        uint16_t* o = out + ((size_t)y * p->w + (size_t)(x0 + i * dx)) * 4;
        int v0 = png_sample(p, row, i, 0);
        switch (p->color) {
        case 0:
            o[0] = o[1] = o[2] = to16(p, v0);
            o[3] = p->has_trns && v0 == p->trns[0] ? 0 : 65535;
            break;
        case 2: {
            int v1 = png_sample(p, row, i, 1), v2 = png_sample(p, row, i, 2);
            o[0] = to16(p, v0), o[1] = to16(p, v1), o[2] = to16(p, v2);
            o[3] = p->has_trns && v0 == p->trns[0] && v1 == p->trns[1] && v2 == p->trns[2] ? 0 : 65535;
            break;
        }
        case 4:
            o[0] = o[1] = o[2] = to16(p, v0);
            o[3] = to16(p, png_sample(p, row, i, 1));
            break;
        default:
            for (int c = 0; c < 4; c++) o[c] = to16(p, c ? png_sample(p, row, i, c) : v0);
            break;
        }
    }
}

static void png_store_row(const PngInfo* p, const uint8_t* row, int pw, uint8_t* out, int y, int x0, int dx) {
    for (int i = 0; i < pw; i++) {
        uint8_t* o = out + ((size_t)y * p->w + (size_t)(x0 + i * dx)) * 4;
        int v0 = png_sample(p, row, i, 0);
        switch (p->color) {
        case 0: // gray
            o[0] = o[1] = o[2] = to8(p, v0);
            o[3] = p->has_trns && v0 == p->trns[0] ? 0 : 255;
            break;
        case 2: { // RGB
            int v1 = png_sample(p, row, i, 1), v2 = png_sample(p, row, i, 2);
            o[0] = to8(p, v0);
            o[1] = to8(p, v1);
            o[2] = to8(p, v2);
            o[3] = p->has_trns && v0 == p->trns[0] && v1 == p->trns[1] && v2 == p->trns[2] ? 0 : 255;
            break;
        }
        case 3: // palette
            memcpy(o, p->palette[v0 < p->palette_n ? v0 : 0], 4);
            break;
        case 4: // gray + alpha
            o[0] = o[1] = o[2] = to8(p, v0);
            o[3] = to8(p, png_sample(p, row, i, 1));
            break;
        default: // RGBA
            for (int c = 0; c < 4; c++) o[c] = to8(p, c ? png_sample(p, row, i, c) : v0);
            break;
        }
    }
}

uint8_t* png_decode_rgba(const uint8_t* data, size_t len, int* width, int* height, char* err, size_t err_cap) {
    return png_decode_rgba16(data, len, width, height, NULL, err, err_cap);
}

uint8_t* png_decode_rgba16(const uint8_t* data, size_t len, int* width, int* height, uint16_t** out16, char* err, size_t err_cap) {
    if (out16) *out16 = NULL;
    static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    if (len < 8 || memcmp(data, sig, 8) != 0) {
        set_err(err, err_cap, N_("Não é um arquivo PNG."));
        return NULL;
    }
    PngInfo p;
    memset(&p, 0, sizeof p);
    for (int i = 0; i < 256; i++) p.palette[i][3] = 255;
    int interlace = 0;
    uint8_t* idat = NULL;
    size_t idat_len = 0, idat_cap = 0;
    bool have_ihdr = false;
    size_t pos = 8;
    while (pos + 12 <= len) { // chunks: length, type, data, CRC (not checked)
        uint32_t clen = get_u32(data + pos);
        const uint8_t* type = data + pos + 4;
        const uint8_t* c = data + pos + 8;
        if (clen > len - pos - 12) break;
        if (memcmp(type, "IHDR", 4) == 0 && clen >= 13) {
            p.w = (int)get_u32(c);
            p.h = (int)get_u32(c + 4);
            p.depth = c[8];
            p.color = c[9];
            interlace = c[12];
            have_ihdr = c[10] == 0 && c[11] == 0;
        } else if (memcmp(type, "PLTE", 4) == 0) {
            p.palette_n = (int)(clen / 3 > 256 ? 256 : clen / 3);
            for (int i = 0; i < p.palette_n; i++) memcpy(p.palette[i], c + i * 3, 3);
        } else if (memcmp(type, "tRNS", 4) == 0) {
            if (p.color == 3) {
                for (uint32_t i = 0; i < clen && i < 256; i++) p.palette[i][3] = c[i];
            } else if (p.color == 0 && clen >= 2) {
                p.has_trns = true;
                p.trns[0] = (uint16_t)((c[0] << 8) | c[1]);
            } else if (p.color == 2 && clen >= 6) {
                p.has_trns = true;
                for (int k = 0; k < 3; k++) p.trns[k] = (uint16_t)((c[k * 2] << 8) | c[k * 2 + 1]);
            }
        } else if (memcmp(type, "IDAT", 4) == 0) {
            if (idat_len + clen > idat_cap) {
                size_t nc = (idat_len + clen) * 2;
                uint8_t* q = realloc(idat, nc);
                if (!q) break;
                idat = q;
                idat_cap = nc;
            }
            memcpy(idat + idat_len, c, clen);
            idat_len += clen;
        } else if (memcmp(type, "IEND", 4) == 0) {
            break;
        }
        pos += 12 + clen;
    }
    static const int channels[7] = { 1, 0, 3, 1, 2, 0, 4 };
    bool low_depth = p.depth == 1 || p.depth == 2 || p.depth == 4 || p.depth == 8;
    bool valid_depth = p.color == 3 ? low_depth : (p.color == 0 ? low_depth || p.depth == 16 : (p.depth == 8 || p.depth == 16));
    if (!have_ihdr || p.w <= 0 || p.h <= 0 || p.w > 32768 || p.h > 32768 || p.color > 6 || channels[p.color] == 0 ||
        !valid_depth || interlace > 1 || !idat || (p.color == 3 && p.palette_n == 0)) {
        set_err(err, err_cap, !idat ? N_("PNG sem dados de imagem.") : N_("PNG com formato não suportado ou corrompido."));
        free(idat);
        return NULL;
    }
    p.channels = channels[p.color];
    int bits_pp = p.channels * p.depth, bpp = bits_pp >= 8 ? bits_pp / 8 : 1;

    // Passes: the whole image, or Adam7's seven.
    static const int ax[7] = { 0, 4, 0, 2, 0, 1, 0 }, ay[7] = { 0, 0, 4, 0, 2, 0, 1 };
    static const int adx[7] = { 8, 8, 4, 4, 2, 2, 1 }, ady[7] = { 8, 8, 8, 4, 4, 2, 2 };
    int npass = interlace ? 7 : 1;
    int px0[7], py0[7], pdx[7], pdy[7], pw[7], ph[7];
    size_t raw_len = 0;
    for (int k = 0; k < npass; k++) {
        px0[k] = interlace ? ax[k] : 0;
        py0[k] = interlace ? ay[k] : 0;
        pdx[k] = interlace ? adx[k] : 1;
        pdy[k] = interlace ? ady[k] : 1;
        pw[k] = p.w > px0[k] ? (p.w - px0[k] + pdx[k] - 1) / pdx[k] : 0;
        ph[k] = p.h > py0[k] ? (p.h - py0[k] + pdy[k] - 1) / pdy[k] : 0;
        if (pw[k] && ph[k]) raw_len += (((size_t)pw[k] * bits_pp + 7) / 8 + 1) * ph[k];
    }
    uint8_t* raw = malloc(raw_len);
    uint8_t* out = malloc((size_t)p.w * p.h * 4);
    uint16_t* o16 = out16 && p.depth == 16 ? malloc((size_t)p.w * p.h * 4 * sizeof(uint16_t)) : NULL; // NULL: 8 bits only
    if (!raw || !out || !zlib_inflate(idat, idat_len, raw, raw_len)) {
        set_err(err, err_cap, !raw || !out ? N_("Memória insuficiente para a imagem.") : N_("Dados PNG corrompidos (inflate)."));
        free(raw);
        free(out);
        free(idat);
        return NULL;
    }
    free(idat);
    size_t at = 0;
    for (int k = 0; k < npass; k++) {
        if (!pw[k] || !ph[k]) continue;
        size_t stride = ((size_t)pw[k] * bits_pp + 7) / 8;
        if (!unfilter(raw + at, ph[k], stride, bpp)) {
            set_err(err, err_cap, N_("Filtro PNG inválido."));
            free(raw);
            free(out);
            return NULL;
        }
        for (int y = 0; y < ph[k]; y++) {
            png_store_row(&p, raw + at + (size_t)y * (stride + 1) + 1, pw[k], out, py0[k] + y * pdy[k], px0[k], pdx[k]);
            if (o16) png_store_row16(&p, raw + at + (size_t)y * (stride + 1) + 1, pw[k], o16, py0[k] + y * pdy[k], px0[k], pdx[k]);
        }
        at += (stride + 1) * ph[k];
    }
    free(raw);
    *width = p.w;
    *height = p.h;
    if (out16) *out16 = o16;
    return out;
}

uint8_t* png_read_rgba(const char* path_utf8, int* width, int* height, char* err, size_t err_cap) {
    ImageDecoded img;
    if (!image_read_file(path_utf8, &img, err, err_cap)) return NULL;
    uint8_t* px = img.rgba8;
    if (!px) px = image_decoded_to_rgba8(&img); // a float image through the sRGB curve
    else img.rgba8 = NULL;
    *width = img.w;
    *height = img.h;
    image_decoded_free(&img);
    if (!px) set_err(err, err_cap, N_("Memória insuficiente para a imagem."));
    return px;
}

// ---------------------------------------------------------------------------
// UDIM tiles
// ---------------------------------------------------------------------------

static const char* const TILE_TOKENS[2] = { "<UDIM>", "<UVTILE>" };

// The token in a key: its position and which one (0 UDIM, 1 UVTILE); NULL without one.
static const char* tile_token(const char* key, int* which) {
    if (!key) return NULL;
    for (int k = 0; k < 2; k++) {
        const char* t = strstr(key, TILE_TOKENS[k]);
        if (t) {
            if (which) *which = k;
            return t;
        }
    }
    return NULL;
}

bool image_key_is_tiled(const char* key) { return tile_token(key, NULL) != NULL; }

void image_tile_key(const char* pattern, int tile, char* out, size_t cap) {
    int which = 0;
    const char* t = tile_token(pattern, &which);
    if (!t) {
        snprintf(out, cap, "%s", pattern ? pattern : "");
        return;
    }
    char num[32];
    if (which == 0) snprintf(num, sizeof num, "%d", tile);
    else snprintf(num, sizeof num, "u%d_v%d", (tile - IMAGE_UDIM_FIRST) % 10 + 1, (tile - IMAGE_UDIM_FIRST) / 10 + 1);
    snprintf(out, cap, "%.*s%s%s", (int)(t - pattern), pattern, num, t + strlen(TILE_TOKENS[which]));
}

static const char* file_part(const char* path) {
    const char* name = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') name = c + 1;
    return name;
}

static bool is_digit(char c) { return c >= '0' && c <= '9'; }
static bool is_sep(char c) { return c == '.' || c == '_' || c == '-'; }

bool image_tile_tokenize(const char* path, char* out, size_t cap) {
    if (!path) return false;
    const char* name = file_part(path);
    int dir_len = (int)(name - path);
    if (strchr(name, '<')) { // already tokenized: left alone (Blender's check)
        snprintf(out, cap, "%s", path);
        return image_key_is_tiled(path);
    }
    // Regex (.*[._-])([12]\d{3})([._-].*): the last such number.
    int n = (int)strlen(name);
    for (int p = n - 5; p >= 1; p--) {
        if (is_sep(name[p - 1]) && (name[p] == '1' || name[p] == '2') && is_digit(name[p + 1]) && is_digit(name[p + 2]) &&
            is_digit(name[p + 3]) && is_sep(name[p + 4])) {
            snprintf(out, cap, "%.*s%.*s<UDIM>%s", dir_len, path, p, name, name + p + 4);
            return true;
        }
    }
    // Regex (.*)(u\d{1,2}_v\d{1,3})(\D.*): the last such "u#_v#" followed by something else than a digit.
    for (int p = n - 1; p >= 0; p--) {
        if (name[p] != 'u') continue;
        int q = p + 1, du = 0, dv = 0;
        while (is_digit(name[q])) q++, du++;
        if (du < 1 || du > 2 || name[q] != '_' || name[q + 1] != 'v') continue;
        q += 2;
        while (is_digit(name[q])) q++, dv++;
        if (dv < 1 || dv > 3 || name[q] == '\0') continue;
        snprintf(out, cap, "%.*s%.*s<UVTILE>%s", dir_len, path, p, name, name + q);
        return true;
    }
    return false;
}

typedef struct DetectCtx {
    const char* prefix; // the file name before and after the token
    const char* suffix;
    int which;
    int* tiles;
    int cap, count;
    bool invalid;
} DetectCtx;

// Reads digits; -1 without any.
static int read_number(const char** s) {
    int v = 0, k = 0;
    while (is_digit(**s) && k < 9) v = v * 10 + (*(*s)++ - '0'), k++;
    return k ? v : -1;
}

static void detect_file(void* user, const char* name) {
    DetectCtx* c = user;
    size_t pl = strlen(c->prefix);
    if (strncmp(name, c->prefix, pl) != 0) return;
    const char* s = name + pl;
    int id;
    if (c->which == 0) {
        id = read_number(&s);
        if (id < 0) return;
    } else {
        if (*s++ != 'u') return;
        int u = read_number(&s);
        if (u < 0 || *s++ != '_' || *s++ != 'v') return;
        int v = read_number(&s);
        if (v < 0) return;
        id = IMAGE_UDIM_FIRST + (u - 1) + (v - 1) * 10;
    }
    if (strcmp(s, c->suffix) != 0) return;
    if (id < IMAGE_UDIM_FIRST || id > IMAGE_UDIM_MAX) {
        c->invalid = true;
        return;
    }
    for (int i = 0; i < c->count; i++)
        if (c->tiles[i] == id) return;
    if (c->count < c->cap) c->tiles[c->count++] = id;
}

static int cmp_int(const void* a, const void* b) {
    int x = *(const int*)a, y = *(const int*)b;
    return (x > y) - (x < y);
}

int image_detect_tiles(const char* pattern, int* tiles, int cap) {
    int which = 0;
    const char* t = tile_token(pattern, &which);
    if (!t || image_is_generated(pattern)) return -1;
    const char* name = file_part(pattern);
    if (t < name) return -1; // the token is in a folder name
    char dir[TL_IMAGE_PATH_LEN], prefix[TL_IMAGE_PATH_LEN];
    snprintf(dir, sizeof dir, "%.*s", (int)(name - pattern), pattern);
    snprintf(prefix, sizeof prefix, "%.*s", (int)(t - name), name);
    DetectCtx c = { prefix, t + strlen(TILE_TOKENS[which]), which, tiles, cap, 0, false };
    if (!tl_list_dir(dir, detect_file, &c) || c.invalid || c.count == 0) return -1;
    qsort(tiles, (size_t)c.count, sizeof *tiles, cmp_int);
    return c.count;
}

// ---------------------------------------------------------------------------
// Image cache
// ---------------------------------------------------------------------------

static TlImage** g_images;
static int g_image_count, g_image_cap;

typedef struct KeyProvider { char prefix[32]; ImageKeyProvider fn; } KeyProvider;
#define IMAGE_PROVIDERS 8
static KeyProvider g_providers[IMAGE_PROVIDERS];
typedef struct FloatProvider { char prefix[32]; ImageFloatProvider fn; } FloatProvider;
static FloatProvider g_float_providers[IMAGE_PROVIDERS];

void image_set_float_provider(const char* prefix, ImageFloatProvider fn) {
    for (int i = 0; i < IMAGE_PROVIDERS; i++)
        if (!g_float_providers[i].fn || strcmp(g_float_providers[i].prefix, prefix) == 0) {
            snprintf(g_float_providers[i].prefix, sizeof g_float_providers[i].prefix, "%s", prefix);
            g_float_providers[i].fn = fn;
            return;
        }
}

static ImageFloatProvider float_provider_of(const char* key) {
    for (int i = 0; i < IMAGE_PROVIDERS && g_float_providers[i].fn; i++)
        if (strncmp(key, g_float_providers[i].prefix, strlen(g_float_providers[i].prefix)) == 0) return g_float_providers[i].fn;
    return NULL;
}

void image_set_key_provider(const char* prefix, ImageKeyProvider fn) {
    for (int i = 0; i < IMAGE_PROVIDERS; i++)
        if (!g_providers[i].fn || strcmp(g_providers[i].prefix, prefix) == 0) {
            snprintf(g_providers[i].prefix, sizeof g_providers[i].prefix, "%s", prefix);
            g_providers[i].fn = fn;
            return;
        }
}

typedef struct Key16Provider { char prefix[32]; ImageKey16Provider fn; } Key16Provider;
static Key16Provider g_providers16[4];

void image_set_key16_provider(const char* prefix, ImageKey16Provider fn) {
    for (int i = 0; i < 4; i++)
        if (!g_providers16[i].fn || strcmp(g_providers16[i].prefix, prefix) == 0) {
            snprintf(g_providers16[i].prefix, sizeof g_providers16[i].prefix, "%s", prefix);
            g_providers16[i].fn = fn;
            return;
        }
}

static ImageKey16Provider provider16_of(const char* key) {
    for (int i = 0; i < 4 && g_providers16[i].fn; i++)
        if (strncmp(key, g_providers16[i].prefix, strlen(g_providers16[i].prefix)) == 0) return g_providers16[i].fn;
    return NULL;
}

// The 16-bit samples (top row first, straight alpha) as the renderers' RGBA16 texels (bottom row first), and the
// 8-bit view from them when rgba is NULL. Takes s16.
static uint8_t* take16(TlImage* im, uint16_t* s16, int w, int h, uint8_t* rgba) {
    bool opaque = true; // with alpha: the 8-bit path (its alpha modes), no 16-bit texels
    for (size_t i = 3; opaque && i < (size_t)w * h * 4; i += 4) opaque = s16[i] == 65535;
    uint32_t* t16 = opaque ? malloc(sizeof(uint32_t) * 2 * (size_t)w * h) : NULL;
    if (!rgba) rgba = malloc((size_t)w * h * 4);
    if (!t16 || !rgba) {
        if (rgba && !t16) { // the 8-bit view still
            size_t n = (size_t)w * h * 4;
            for (size_t i = 0; i < n; i++) rgba[i] = (uint8_t)((s16[i] * 255u + 32767u) / 65535u);
        }
        free(t16);
        free(s16);
        return rgba;
    }
    for (int y = 0; y < h; y++) {
        const uint16_t* src = s16 + (size_t)(h - 1 - y) * w * 4;
        uint32_t* d = t16 + (size_t)y * w * 2;
        for (int x = 0; x < w; x++) {
            const uint16_t* c = src + (size_t)x * 4;
            d[x * 2] = (uint32_t)c[0] | (uint32_t)c[1] << 16;
            d[x * 2 + 1] = (uint32_t)c[2] | (uint32_t)c[3] << 16;
        }
    }
    if (rgba && !im->tex16) { // 8-bit view, top row first like the providers'
        size_t n = (size_t)w * h * 4;
        for (size_t i = 0; i < n; i++) rgba[i] = (uint8_t)((s16[i] * 255u + 32767u) / 65535u);
    }
    free(s16);
    im->tex16 = t16;
    return rgba;
}

static ImageKeyProvider provider_of(const char* key) {
    for (int i = 0; i < IMAGE_PROVIDERS && g_providers[i].fn; i++)
        if (strncmp(key, g_providers[i].prefix, strlen(g_providers[i].prefix)) == 0) return g_providers[i].fn;
    return NULL;
}

bool image_key_provided(const char* key) {
    return key && (provider_of(key) != NULL || float_provider_of(key) != NULL || provider16_of(key) != NULL);
}

static float srgb_encode(float c) {
    if (!(c > 0.0f)) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return c < 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

// A float image: its floats and RGBE texels bottom row first, and an sRGB 8-bit view for everything else.
static void load_hdr(TlImage* im, float* f, int w, int h) {
    size_t n = (size_t)w * h;
    float* fl = malloc(sizeof(float) * 4 * n);
    uint32_t* rgbe = malloc(sizeof(uint32_t) * n);
    uint32_t* t = malloc(sizeof(uint32_t) * n);
    if (!fl || !rgbe || !t) {
        free(f), free(fl), free(rgbe), free(t);
        set_err(im->error, sizeof im->error, N_("Memória insuficiente para a imagem."));
        return;
    }
    for (int y = 0; y < h; y++) {
        const float* src = f + (size_t)(h - 1 - y) * w * 4;
        float* dst = fl + (size_t)y * w * 4;
        memcpy(dst, src, sizeof(float) * 4 * (size_t)w);
        for (int x = 0; x < w; x++) {
            const float* c = src + (size_t)x * 4;
            size_t i = (size_t)y * w + x;
            rgbe[i] = rgbe_from_float(c[0], c[1], c[2]);
            uint32_t r = (uint32_t)(srgb_encode(c[0]) * 255.0f + 0.5f), g = (uint32_t)(srgb_encode(c[1]) * 255.0f + 0.5f);
            uint32_t b = (uint32_t)(srgb_encode(c[2]) * 255.0f + 0.5f);
            t[i] = r | g << 8 | b << 16 | 0xff000000u;
        }
    }
    free(f);
    im->hdr = fl;
    im->rgbe = rgbe;
    im->texels = t;
    im->width = w;
    im->height = h;
}

void image_data_free(TlImage* im) {
    free(im->texels);
    free(im->raw);
    free(im->opaque);
    im->texels = im->raw = im->opaque = NULL;
    free(im->hdr);
    free(im->rgbe);
    free(im->tex16);
    im->hdr = NULL;
    im->rgbe = NULL;
    im->tex16 = NULL;
    im->width = im->height = 0;
    im->has_alpha = false;
}

// raw: the file's own texels (straight alpha), from the associated ones by dividing the alpha back out (exact where it
// is 255 or 0; elsewhere within a level, which is what the renderers keep of a byte image anyway).
static void make_raw(TlImage* im, const uint8_t* rgba) {
    size_t n = (size_t)im->width * im->height;
    im->raw = malloc(sizeof(uint32_t) * n);
    if (!im->raw) return;
    for (int y = 0; y < im->height; y++) {
        const uint8_t* src = rgba + (size_t)(im->height - 1 - y) * im->width * 4;
        for (int x = 0; x < im->width; x++, src += 4)
            im->raw[(size_t)y * im->width + x] = src[0] | (uint32_t)src[1] << 8 | (uint32_t)src[2] << 16 | (uint32_t)src[3] << 24;
    }
}

static void image_decode(TlImage* im, bool with_raw);
static void finish_rgba(TlImage* im, uint8_t* rgba, int w, int h, bool with_raw);

bool image_load_file(TlImage* im, const char* path_utf8) {
    image_data_free(im);
    im->error[0] = '\0';
    snprintf(im->path, sizeof im->path, "%s", path_utf8 ? path_utf8 : "");
    image_decode(im, true);
    return im->texels != NULL;
}

static void image_load(TlImage* im) {
    image_data_free(im);
    im->error[0] = '\0';
    im->revision++;
    image_decode(im, false);
    im->cpu_rev = im->gpu_rev; // fresh texels
}

static void image_decode(TlImage* im, bool with_raw) {
    int w = 0, h = 0;
    ImageKeyProvider prov = with_raw ? NULL : provider_of(im->path);
    ImageFloatProvider fprov = with_raw ? NULL : float_provider_of(im->path);
    if (fprov) {
        float* f = fprov(im->path, &w, &h, im->error, sizeof im->error);
        if (f) load_hdr(im, f, w, h);
        return;
    }
    bool gen = !with_raw && image_is_generated(im->path);
    uint8_t* rgba = NULL;
    ImageKey16Provider p16 = with_raw ? NULL : provider16_of(im->path);
    if (p16) {
        uint16_t* s16 = p16(im->path, &w, &h, im->error, sizeof im->error);
        if (s16) rgba = take16(im, s16, w, h, NULL);
    } else if (prov) rgba = prov(im->path, &w, &h, im->error, sizeof im->error);
    else if (gen) rgba = image_generated_rgba(im->path, &w, &h, im->error, sizeof im->error);
    else { // a file of any format (image_read.h): float ones keep their floats
        // the file as read (image_cache_watch reads it again when another program writes it; -1: not there yet)
        if (!tl_file_info(im->path, &im->file_size, &im->file_mtime)) im->file_mtime = -1, im->file_size = 0;
        ImageDecoded img;
        if (!image_read_file(im->path, &img, im->error, sizeof im->error)) return;
        if (img.rgbaf) {
            load_hdr(im, img.rgbaf, img.w, img.h); // takes the floats
            return;
        }
        rgba = img.rgba8;
        w = img.w;
        h = img.h;
        if (img.rgba16) rgba = take16(im, img.rgba16, w, h, rgba); // a 16-bit PNG: its 16 bits for the renderers
    }
    finish_rgba(im, rgba, w, h, with_raw);
}

// The 8-bit texels (associated, bottom row first) from top-first straight RGBA8; frees rgba.
static void finish_rgba(TlImage* im, uint8_t* rgba, int w, int h, bool with_raw) {
    if (!rgba) return;
    uint32_t* t = malloc(sizeof(uint32_t) * (size_t)w * h);
    if (!t) {
        free(rgba);
        set_err(im->error, sizeof im->error, N_("Memória insuficiente para a imagem."));
        return;
    }
    for (int y = 0; y < h; y++) {
        const uint8_t* src = rgba + (size_t)(h - 1 - y) * w * 4; // bottom row first
        for (int x = 0; x < w; x++) {
            const uint8_t* c = src + (size_t)x * 4;
            uint32_t r = c[0], g = c[1], b = c[2], a = c[3];
            if (a < 255) {
                im->has_alpha = true;
                r = (r * a + 127) / 255;
                g = (g * a + 127) / 255;
                b = (b * a + 127) / 255;
            }
            t[(size_t)y * w + x] = r | (g << 8) | (b << 16) | (a << 24);
        }
    }
    im->texels = t;
    im->width = w;
    im->height = h;
    if (with_raw && im->has_alpha) make_raw(im, rgba);
    free(rgba);
}

static TlImage* image_find(const char* path) {
    for (int i = 0; i < g_image_count; i++)
        if (strcmp(g_images[i]->path, path) == 0) return g_images[i];
    return NULL;
}

static TlImage* cache_new(const char* path_utf8) {
    if (g_image_count == g_image_cap) {
        int nc = g_image_cap ? g_image_cap * 2 : 16;
        TlImage** q = realloc(g_images, sizeof *q * (size_t)nc);
        if (!q) return NULL;
        g_images = q;
        g_image_cap = nc;
    }
    TlImage* im = calloc(1, sizeof *im);
    if (!im) return NULL;
    snprintf(im->path, sizeof im->path, "%s", path_utf8);
    g_images[g_image_count++] = im;
    return im;
}

// A tiled entry's size: its first readable tile's.
static void tiled_size(TlImage* im) {
    im->width = im->height = 0;
    for (int i = 0; i < im->tile_count; i++)
        if (im->tile[i] && im->tile[i]->texels) {
            im->width = im->tile[i]->width;
            im->height = im->tile[i]->height;
            return;
        }
}

static void tiles_free(TlImage* im) {
    free(im->tile_number);
    free((void*)im->tile);
    im->tile_number = NULL;
    im->tile = NULL;
    im->tile_count = 0;
}

// Points a tiled entry at its tiles (sorted by number; repeated numbers keep the first).
static void tiles_set(TlImage* im, const ImageTileSource* src, int count, bool given) {
    tiles_free(im);
    im->tiles_given = given;
    im->revision++;
    if (count <= 0) return;
    int* order = malloc(sizeof *order * (size_t)count);
    im->tile_number = malloc(sizeof *im->tile_number * (size_t)count);
    im->tile = malloc(sizeof *im->tile * (size_t)count);
    if (!order || !im->tile_number || !im->tile) {
        free(order);
        tiles_free(im);
        return;
    }
    for (int i = 0; i < count; i++) order[i] = i;
    for (int i = 1; i < count; i++) // insertion sort by number: lists are short and nearly sorted
        for (int j = i; j > 0 && src[order[j]].number < src[order[j - 1]].number; j--) {
            int t = order[j];
            order[j] = order[j - 1];
            order[j - 1] = t;
        }
    for (int i = 0; i < count; i++) {
        const ImageTileSource* t = &src[order[i]];
        if (im->tile_count && im->tile_number[im->tile_count - 1] == t->number) continue;
        im->tile_number[im->tile_count] = t->number;
        im->tile[im->tile_count] = image_key_is_tiled(t->key) ? NULL : image_cache_get(t->key);
        im->tile_count++;
    }
    free(order);
    tiled_size(im);
}

// The tiles of a tiled key nobody listed: the files in its folder, else tile 1001 (a generated tiled image's, or the
// file 1001 that may still appear).
static void tiles_detect(TlImage* im) {
    int found[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
    int n = image_detect_tiles(im->path, found, (int)(sizeof found / sizeof *found));
    if (n <= 0) {
        found[0] = IMAGE_UDIM_FIRST;
        n = 1;
    }
    ImageTileSource* src = malloc(sizeof *src * (size_t)n);
    if (!src) return;
    for (int i = 0; i < n; i++) {
        src[i].number = found[i];
        image_tile_key(im->path, found[i], src[i].key, sizeof src[i].key);
    }
    tiles_set(im, src, n, false);
    free(src);
}

const TlImage* image_cache_get(const char* path_utf8) {
    if (!path_utf8 || !path_utf8[0]) return NULL;
    TlImage* im = image_find(path_utf8);
    if (im) return im;
    if (video_path_is_movie(path_utf8) && !provider_of(path_utf8)) { // a movie nobody set a frame for: its first one
        im = image_cache_animated_entry(path_utf8, VIDEO_MOVIE);
        if (im && im->anim_frame < 0) video_in_show(path_utf8, VIDEO_MOVIE, 1, true, im);
        return im;
    }
    im = cache_new(path_utf8);
    if (!im) return NULL;
    if (image_key_is_tiled(path_utf8)) tiles_detect(im);
    else image_load(im);
    return im;
}

// A PNG or JPEG file, by its first bytes (the formats image_cache_prefetch decodes on the thread pool)
static bool file_is_png_jpeg(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t h[8] = { 0 };
    size_t n = fread(h, 1, sizeof h, f);
    fclose(f);
    static const uint8_t png[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
    return (n == 8 && memcmp(h, png, 8) == 0) || (n >= 3 && h[0] == 0xFF && h[1] == 0xD8 && h[2] == 0xFF);
}

static void prefetch_one(void* arg, int i) { image_load(((TlImage**)arg)[i]); }

// One key (or, for a UDIM key not read yet, each tile file it finds) into the list of entries to decode
static void prefetch_add(const char* k, TlImage*** todo, int* m, int* cap) {
    if (!k || !k[0] || image_find(k)) return;
    if (image_key_is_tiled(k)) { // its tiles: plain entries the tiled one takes when image_cache_get makes it
        int found[IMAGE_UDIM_MAX - IMAGE_UDIM_FIRST + 1];
        int nt = image_detect_tiles(k, found, (int)(sizeof found / sizeof *found));
        for (int t = 0; t < nt; t++) {
            char tk[TL_IMAGE_PATH_LEN];
            image_tile_key(k, found[t], tk, sizeof tk);
            if (!image_key_is_tiled(tk)) prefetch_add(tk, todo, m, cap);
        }
        return;
    }
    if (video_path_is_movie(k) || provider_of(k) || float_provider_of(k) || image_is_generated(k) || !file_is_png_jpeg(k))
        return; // loaded on first use, as before
    if (*m == *cap) {
        int nc = *cap ? *cap * 2 : 64;
        TlImage** q = realloc(*todo, sizeof *q * (size_t)nc);
        if (!q) return;
        *todo = q;
        *cap = nc;
    }
    TlImage* im = cache_new(k); // the entry now (in order, on this thread): image_cache_get finds it
    if (im) (*todo)[(*m)++] = im;
}

void image_cache_prefetch(const char* const* keys, int n) {
    TlImage** todo = NULL;
    int m = 0, cap = 0;
    for (int i = 0; i < n; i++) prefetch_add(keys[i], &todo, &m, &cap);
    if (m) {
        crc_init(); // the decoders' tables, before the threads read them
        inflate_fixed_init();
        jpeg_tables_init();
        if (m == 1) prefetch_one(todo, 0);
        else tl_parallel_for(m, prefetch_one, todo);
    }
    free(todo);
}

TlImage* image_cache_animated_entry(const char* key, int kind) {
    if (!key || !key[0] || kind == VIDEO_NONE) return NULL;
    TlImage* im = image_find(key);
    if (!im) {
        im = cache_new(key);
        if (!im) return NULL;
        im->anim_frame = -1;
    } else if (im->anim_kind == VIDEO_NONE) {
        im->anim_frame = -1; // was a still: the frames replace it
    }
    im->anim_kind = kind;
    return im;
}

void image_cache_set_tiles(const char* key, const ImageTileSource* tiles, int count) {
    if (!image_key_is_tiled(key)) return;
    TlImage* im = image_find(key);
    if (!im) im = cache_new(key);
    if (!im) return;
    if (im->tiles_given && im->tile_count == count) { // the same list (in the same order) changes nothing
        bool same = true;
        for (int i = 0; i < count && same; i++)
            same = im->tile_number[i] == tiles[i].number && strcmp(im->tile[i] ? im->tile[i]->path : "", tiles[i].key) == 0;
        if (same) {
            tiled_size(im); // a tile reloaded may have changed size
            return;
        }
    }
    tiles_set(im, tiles, count, true);
}

// The entry of a key without loading it.
const TlImage* image_cache_peek(const char* key) { return key && key[0] ? image_find(key) : NULL; }

const TlImage* image_tile_get(const TlImage* im, int number) {
    if (!im) return NULL;
    if (!image_key_is_tiled(im->path)) return number == IMAGE_UDIM_FIRST ? im : NULL;
    int lo = 0, hi = im->tile_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) / 2;
        if (im->tile_number[mid] == number) return im->tile[mid];
        if (im->tile_number[mid] < number) lo = mid + 1;
        else hi = mid - 1;
    }
    return NULL;
}

// The file's texels are read again on the first request (only images with alpha differ from the associated
// ones, and few of them are data or Channel Packed: keeping them all would double the memory of those images).
static ImageGpuSourceFn g_gpu_source;
static ImageGpuSyncFn g_gpu_sync;
static int g_gpu_syncs;

void image_set_gpu_hooks(ImageGpuSourceFn source, ImageGpuSyncFn sync) {
    g_gpu_source = source;
    g_gpu_sync = sync;
}

bool image_gpu_source(const TlImage* im, ImageGpuSource* out) { return im && g_gpu_source && g_gpu_source(im, out); }

void image_cache_gpu_touch(const char* key) {
    TlImage* im = key ? image_find(key) : NULL;
    if (im) im->gpu_rev++;
}

// The texels of an image made on the GPU, read back when the device's are newer
static void gpu_sync(TlImage* im) {
    if (!im || im->gpu_rev == im->cpu_rev || !im->texels) return;
    if (g_gpu_sync) g_gpu_sync(im);
    im->cpu_rev = im->gpu_rev;
    g_gpu_syncs++;
}

int image_gpu_sync_count(void) { return g_gpu_syncs; }

const uint32_t* image_texels(const TlImage* cim, ImageTexels kind) {
    TlImage* im = (TlImage*)cim;
    gpu_sync(im);
    if (!im || !im->texels || !im->has_alpha || kind == IMAGE_TEXELS_ASSOCIATED) return im ? im->texels : NULL;
    size_t n = (size_t)im->width * im->height;
    if (!im->raw && im->anim_kind) return im->texels; // a frame brings its raw texels (none: its alpha was lost)
    if (!im->raw) {
        int w = 0, h = 0;
        char err[160];
        uint8_t* rgba = png_read_rgba(im->path, &w, &h, err, sizeof err);
        uint32_t* t = rgba && w == im->width && h == im->height ? malloc(sizeof(uint32_t) * n) : NULL;
        if (t) {
            for (int y = 0; y < h; y++) {
                const uint8_t* src = rgba + (size_t)(h - 1 - y) * w * 4;
                for (int x = 0; x < w; x++, src += 4)
                    t[(size_t)y * w + x] =
                        src[0] | (uint32_t)src[1] << 8 | (uint32_t)src[2] << 16 | (uint32_t)src[3] << 24;
            }
        }
        free(rgba);
        if (!t) return im->texels; // the file changed or is gone: keep what was loaded
        im->raw = t;
    }
    if (kind == IMAGE_TEXELS_RAW) return im->raw;
    if (!im->opaque) {
        im->opaque = malloc(sizeof(uint32_t) * n);
        if (!im->opaque) return im->raw;
        for (size_t i = 0; i < n; i++) im->opaque[i] = im->raw[i] | 0xff000000u;
    }
    return im->opaque;
}

int image_cache_watch(double now) {
    static double next;
    static int cursor;
    if (now < next || g_image_count <= 0) return 0;
    next = now + 0.25;
    int budget = g_image_count / 4 + 1; // every image about once a second
    int reloaded = 0;
    for (int k = 0; k < budget && k < g_image_count; k++) {
        if (cursor >= g_image_count) cursor = 0;
        TlImage* im = g_images[cursor++];
        if (!im || !im->file_mtime || im->anim_kind || image_key_is_tiled(im->path)) continue; // not a file of its own
        int64_t size = 0, mt = 0;
        bool there = tl_file_info(im->path, &size, &mt);
        if (!there || (mt == im->file_mtime && size == im->file_size)) continue;
        image_cache_reload(im->path);
        reloaded++;
    }
    return reloaded;
}

void image_cache_reload(const char* path_utf8) {
    TlImage* im = path_utf8 ? image_find(path_utf8) : NULL;
    if (!im) return;
    if (im->anim_kind) { // the file read again: the frame shown comes back from it
        int frame = im->anim_frame;
        video_in_reload(im->path);
        im->anim_frame = -1;
        video_in_show(im->path, im->anim_kind, frame >= 0 ? frame : 1, true, im);
        return;
    }
    if (image_key_is_tiled(im->path)) { // every tile, and the list again when it came from the folder
        for (int i = 0; i < im->tile_count; i++)
            if (im->tile[i]) image_load((TlImage*)im->tile[i]);
        if (im->tiles_given) {
            im->revision++;
            tiled_size(im);
        } else {
            tiles_detect(im);
        }
        return;
    }
    image_load(im);
    for (int i = 0; i < g_image_count; i++) { // the tiled images showing it see the change
        TlImage* t = g_images[i];
        for (int k = 0; k < t->tile_count; k++)
            if (t->tile[k] == im) {
                t->revision++;
                tiled_size(t);
                break;
            }
    }
}

void image_cache_clear(void) {
    for (int i = 0; i < g_image_count; i++) {
        free(g_images[i]->texels);
        free(g_images[i]->raw);
        free(g_images[i]->opaque);
        free(g_images[i]->hdr);
        free(g_images[i]->rgbe);
        tiles_free(g_images[i]);
        free(g_images[i]);
    }
    free(g_images);
    g_images = NULL;
    g_image_count = g_image_cap = 0;
}

const TlImage* image_first_tile(const TlImage* im) {
    if (!im || !image_key_is_tiled(im->path)) return im;
    for (int i = 0; i < im->tile_count; i++)
        if (im->tile[i] && im->tile[i]->texels) return im->tile[i];
    return NULL;
}

void image_cache_reload_prefix(const char* prefix) {
    size_t n = prefix ? strlen(prefix) : 0;
    for (int i = 0; n && i < g_image_count; i++) {
        TlImage* im = g_images[i];
        if (strncmp(im->path, prefix, n) != 0) continue;
        if (image_key_is_tiled(im->path)) im->revision++; // its tiles are entries of their own (reloaded here too)
        else image_load(im);
    }
}

void image_cache_drop_prefix(const char* prefix) {
    size_t n = prefix ? strlen(prefix) : 0;
    int k = 0;
    for (int i = 0; i < g_image_count; i++) {
        TlImage* im = g_images[i];
        if (n && strncmp(im->path, prefix, n) == 0 && !image_key_is_tiled(im->path)) {
            free(im->texels);
            free(im->raw);
            free(im->opaque);
            free(im->hdr);
            free(im->rgbe);
            free(im);
            continue;
        }
        g_images[k++] = im;
    }
    g_image_count = k;
}

const uint32_t* image_kernel_texels(const TlImage* im, ImageTexels kind, int* format) {
    gpu_sync((TlImage*)im);
    if (im && im->rgbe) {
        *format = 1;
        return im->rgbe;
    }
    // 16 bits (only made for opaque images: the alpha modes stay on the 8-bit path)
    if (im && im->tex16) {
        *format = 2;
        return im->tex16;
    }
    *format = 0;
    return image_texels(im, kind);
}

void image_cache_put16(const char* key, uint16_t* s16, int w, int h) {
    TlImage* im = key ? image_find(key) : NULL;
    if (!im || !s16 || w < 1 || h < 1) {
        free(s16);
        return;
    }
    image_data_free(im);
    im->error[0] = '\0';
    im->revision++;
    finish_rgba(im, take16(im, s16, w, h, NULL), w, h, false);
}

void image_cache_put_ready(const char* key, int w, int h, uint32_t* texels, uint32_t* tex16, bool has_alpha) {
    TlImage* im = key ? image_find(key) : NULL;
    if (!im || !texels || w < 1 || h < 1) {
        free(texels);
        free(tex16);
        return;
    }
    image_data_free(im);
    im->error[0] = '\0';
    im->revision++;
    im->texels = texels;
    im->tex16 = has_alpha ? NULL : tex16;
    if (has_alpha) free(tex16);
    im->width = w;
    im->height = h;
    im->has_alpha = has_alpha;
}

void image_texels_from_rgba16(const uint16_t* s16, int w, int h, bool bottom_first, uint32_t** texels, uint32_t** tex16,
                              bool* has_alpha) {
    size_t n = (size_t)w * h;
    bool alpha = false;
    for (size_t i = 0; i < n && !alpha; i++) alpha = s16[i * 4 + 3] != 65535;
    uint32_t* t = malloc(sizeof(uint32_t) * n);
    uint32_t* t16 = alpha ? NULL : malloc(sizeof(uint32_t) * 2 * n);
    if (!t || (!alpha && !t16)) {
        free(t);
        free(t16);
        *texels = *tex16 = NULL;
        *has_alpha = false;
        return;
    }
    for (int y = 0; y < h; y++) {
        const uint16_t* src = s16 + (size_t)(bottom_first ? y : h - 1 - y) * w * 4;
        for (int x = 0; x < w; x++) {
            const uint16_t* c = src + (size_t)x * 4;
            size_t i = (size_t)y * w + x;
            uint32_t r = (c[0] * 255u + 32767u) / 65535u, g = (c[1] * 255u + 32767u) / 65535u, b = (c[2] * 255u + 32767u) / 65535u,
                     a = (c[3] * 255u + 32767u) / 65535u;
            if (a < 255) { // associated, as image_decode makes them
                r = (r * a + 127) / 255;
                g = (g * a + 127) / 255;
                b = (b * a + 127) / 255;
            }
            t[i] = r | (g << 8) | (b << 16) | (a << 24);
            if (t16) {
                t16[i * 2] = (uint32_t)c[0] | (uint32_t)c[1] << 16;
                t16[i * 2 + 1] = (uint32_t)c[2] | (uint32_t)c[3] << 16;
            }
        }
    }
    *texels = t;
    *tex16 = t16;
    *has_alpha = alpha;
}

size_t image_kernel_words(const TlImage* im) {
    if (!im) return 0;
    size_t n = (size_t)im->width * im->height;
    return im->rgbe || !im->tex16 ? n : n * 2;
}

void image_cache_make_still(const char* key) {
    TlImage* im = key ? image_find(key) : NULL;
    if (!im || !im->anim_kind) return;
    im->anim_kind = 0;
    im->anim_frame = 0;
    image_load(im);
}

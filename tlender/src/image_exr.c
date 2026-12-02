// OpenEXR in (image_read.h): scanline and tiled images (the top level of mipmaps and ripmaps), multi-part files, and every
// compression of OpenEXR 3: none, RLE, ZIPS, ZIP, PIZ, PXR24, B44, B44A, DWAA and DWAB (the last two lossy: an 8 x 8 DCT
// per block, the colour channels in Y'CbCr, the others zipped or run-length coded). The picture: the plain R, G, B, A
// channels, else a layer's (Blender's multilayer "ViewLayer.Combined.R" first), else Y as gray. PIZ's Huffman and
// wavelet, RLE and the ZIP predictor are image_hdr.c's.
#include "image_read.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"

// image_hdr.c
void exr_unpredict(uint8_t* t, size_t n, uint8_t* out);
bool exr_unrle(const uint8_t* in, size_t n, uint8_t* out, size_t cap);
bool exr_huf_uncompress(const uint8_t* in, size_t n, uint16_t* raw, int nraw);
bool exr_piz_uncompress(const uint8_t* in, size_t n, const int* words, int nchan, int w, int rows, uint8_t* out, size_t out_len);

#define EXR_MAX_CH 128

enum { C_NONE = 0, C_RLE, C_ZIPS, C_ZIP, C_PIZ, C_PXR24, C_B44, C_B44A, C_DWAA, C_DWAB };

typedef struct ExrCh {
    char name[256];
    int type; // 0 uint, 1 half, 2 float
    int xs, ys;
} ExrCh;

typedef struct ExrPart {
    ExrCh ch[EXR_MAX_CH];
    int nch, comp;
    int dw[4];
    bool tiled;
    int tw, th, level_mode;
    uint64_t chunks; // the chunkCount attribute (multi-part), 0: computed
} ExrPart;

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint64_t rd64(const uint8_t* p) { return (uint64_t)rd32(p) | (uint64_t)rd32(p + 4) << 32; }

static int type_bytes(int t) { return t == 1 ? 2 : 4; }

// One header (attributes until a 0 byte). False when damaged.
static bool read_header(const uint8_t* d, size_t n, size_t* pp, ExrPart* part, char* err, size_t cap) {
    size_t p = *pp;
    memset(part, 0, sizeof *part);
    part->dw[2] = part->dw[3] = -1;
    while (p < n && d[p]) {
        const char* name = (const char*)d + p;
        size_t nl = strnlen(name, n - p);
        if (p + nl + 1 >= n) return false;
        const char* type = name + nl + 1;
        size_t tl = strnlen(type, n - p - nl - 1);
        p += nl + tl + 2;
        if (p + 4 > n) return false;
        size_t sz = rd32(d + p);
        p += 4;
        if (sz > n - p) return false;
        const uint8_t* v = d + p;
        if (!strcmp(name, "channels")) {
            size_t q = 0;
            while (q < sz && v[q] && part->nch < EXR_MAX_CH) {
                size_t cl = strnlen((const char*)v + q, sz - q);
                if (q + cl + 17 > sz) return false;
                ExrCh* c = &part->ch[part->nch++];
                snprintf(c->name, sizeof c->name, "%s", (const char*)v + q);
                q += cl + 1;
                c->type = (int)rd32(v + q);
                c->xs = (int)rd32(v + q + 8);
                c->ys = (int)rd32(v + q + 12);
                q += 16;
            }
        } else if (!strcmp(name, "compression") && sz >= 1) {
            part->comp = v[0];
        } else if (!strcmp(name, "dataWindow") && sz >= 16) {
            for (int k = 0; k < 4; k++) part->dw[k] = (int)rd32(v + 4 * k);
        } else if (!strcmp(name, "tiles") && sz >= 9) {
            part->tiled = true;
            part->tw = (int)rd32(v);
            part->th = (int)rd32(v + 4);
            part->level_mode = v[8] & 15;
        } else if (!strcmp(name, "chunkCount") && sz >= 4) {
            part->chunks = rd32(v);
        } else if (!strcmp(name, "type") && sz >= 4) {
            if (strstr((const char*)v, "deep") == (const char*)v) {
                imgr_err(err, cap, N_("OpenEXR profundo (deep) não é suportado."));
                return false;
            }
        }
        p += sz;
    }
    if (p >= n) return false;
    *pp = p + 1;
    return true;
}

// --- The picture's channels ---

static const char* suffix(const char* name) {
    const char* dot = strrchr(name, '.');
    return dot ? dot + 1 : name;
}

static bool same_prefix(const char* a, const char* b) {
    size_t la = (size_t)(suffix(a) - a), lb = (size_t)(suffix(b) - b);
    return la == lb && strncmp(a, b, la) == 0;
}

// pick[0..3]: the channels of R, G, B, A (-1 none); gray: Y alone. Returns a score (higher: a better picture).
static int pick_channels(const ExrPart* p, int pick[4], bool* gray) {
    static const char* const names[4] = { "R", "G", "B", "A" };
    int best = -1, best_score = -1;
    // candidate layers: each distinct prefix among the channels
    for (int c = 0; c < p->nch; c++) {
        bool seen = false;
        for (int e = 0; e < c && !seen; e++) seen = same_prefix(p->ch[e].name, p->ch[c].name);
        if (seen) continue;
        int k[4] = { -1, -1, -1, -1 }, y = -1;
        for (int e = 0; e < p->nch; e++) {
            if (!same_prefix(p->ch[e].name, p->ch[c].name)) continue;
            const char* s = suffix(p->ch[e].name);
            for (int j = 0; j < 4; j++)
                if (!strcmp(s, names[j]) || (j < 3 && !strcmp(s, j == 0 ? "X" : j == 1 ? "Y" : "Z") && 0)) k[j] = e;
            if (!strcmp(s, "Y")) y = e;
        }
        int rgb = (k[0] >= 0) + (k[1] >= 0) + (k[2] >= 0);
        int score = rgb * 10 + (k[3] >= 0) + (y >= 0 && !rgb ? 5 : 0);
        size_t plen = (size_t)(suffix(p->ch[c].name) - p->ch[c].name);
        if (plen == 0) score += 1000;                                        // the plain channels
        else if (strstr(p->ch[c].name, "Combined.") || strstr(p->ch[c].name, "combined.")) score += 500; // Blender
        else if (strstr(p->ch[c].name, "Image.") == p->ch[c].name || strstr(p->ch[c].name, "rgba.")) score += 400;
        if (score > best_score) {
            best_score = score;
            best = c;
            memcpy(pick, k, sizeof k);
            *gray = !rgb && y >= 0;
            if (*gray) pick[0] = y;
        }
    }
    if (best < 0) return -1;
    if (pick[0] < 0 && pick[1] < 0 && pick[2] < 0 && p->nch) { // no colour at all: the first channel as gray
        pick[0] = 0;
        *gray = true;
        best_score = 0;
    }
    return best_score;
}

// --- PXR24 ---

static bool pxr24_uncompress(const uint8_t* in, size_t n, const ExrPart* p, int w, int rows, uint8_t* out, size_t want) {
    size_t tmp_len = 0;
    for (int c = 0; c < p->nch; c++) tmp_len += (size_t)w * (p->ch[c].type == 1 ? 2 : p->ch[c].type == 2 ? 3 : 4);
    tmp_len *= (size_t)rows;
    uint8_t* tmp = malloc(tmp_len + 1);
    if (!tmp) return false;
    if (!imgr_inflate(in, n, tmp, tmp_len)) {
        free(tmp);
        return false;
    }
    const uint8_t* t = tmp;
    uint8_t* o = out;
    for (int y = 0; y < rows; y++)
        for (int c = 0; c < p->nch; c++) {
            int type = p->ch[c].type;
            if ((size_t)(o - out) + (size_t)w * type_bytes(type) > want) {
                free(tmp);
                return false;
            }
            if (type == 1) {
                const uint8_t *p0 = t, *p1 = t + w;
                t += 2 * (size_t)w;
                uint16_t px = 0;
                for (int x = 0; x < w; x++) {
                    px = (uint16_t)(px + ((unsigned)p0[x] << 8 | p1[x]));
                    *o++ = (uint8_t)px, *o++ = (uint8_t)(px >> 8);
                }
            } else {
                int planes = type == 2 ? 3 : 4;
                const uint8_t* pl[4] = { t, t + w, t + 2 * (size_t)w, t + 3 * (size_t)w };
                t += (size_t)planes * w;
                uint32_t px = 0;
                for (int x = 0; x < w; x++) {
                    uint32_t diff = (uint32_t)pl[0][x] << 24 | (uint32_t)pl[1][x] << 16 | (uint32_t)pl[2][x] << 8;
                    if (planes == 4) diff |= pl[3][x];
                    px += diff;
                    for (int k = 0; k < 4; k++) *o++ = (uint8_t)(px >> (8 * k));
                }
            }
        }
    free(tmp);
    return true;
}

// --- B44 / B44A ---

static void b44_unpack14(const uint8_t b[14], uint16_t s[16]) {
    s[0] = (uint16_t)(b[0] << 8 | b[1]);
    unsigned shift = b[2] >> 2, bias = 0x20u << shift;
#define B44(o, prev, expr) s[o] = (uint16_t)(s[prev] + ((unsigned)(expr) << shift) - bias)
    B44(4, 0, ((b[2] << 4) | (b[3] >> 4)) & 0x3f);
    B44(8, 4, ((b[3] << 2) | (b[4] >> 6)) & 0x3f);
    B44(12, 8, b[4] & 0x3f);
    B44(1, 0, b[5] >> 2);
    B44(5, 4, ((b[5] << 4) | (b[6] >> 4)) & 0x3f);
    B44(9, 8, ((b[6] << 2) | (b[7] >> 6)) & 0x3f);
    B44(13, 12, b[7] & 0x3f);
    B44(2, 1, b[8] >> 2);
    B44(6, 5, ((b[8] << 4) | (b[9] >> 4)) & 0x3f);
    B44(10, 9, ((b[9] << 2) | (b[10] >> 6)) & 0x3f);
    B44(14, 13, b[10] & 0x3f);
    B44(3, 2, b[11] >> 2);
    B44(7, 6, ((b[11] << 4) | (b[12] >> 4)) & 0x3f);
    B44(11, 10, ((b[12] << 2) | (b[13] >> 6)) & 0x3f);
    B44(15, 14, b[13] & 0x3f);
#undef B44
    for (int i = 0; i < 16; i++) s[i] = (s[i] & 0x8000) ? (uint16_t)(s[i] & 0x7fff) : (uint16_t)~s[i];
}

static bool b44_uncompress(const uint8_t* in, size_t n, const ExrPart* p, int w, int rows, uint8_t* out, size_t want) {
    size_t line = 0, at = 0;
    for (int c = 0; c < p->nch; c++) line += (size_t)w * type_bytes(p->ch[c].type);
    if (line * rows > want) return false;
    size_t choff = 0; // the channel's offset in a line
    for (int c = 0; c < p->nch; c++) {
        int type = p->ch[c].type;
        if (type != 1) { // stored as is
            size_t bytes = (size_t)w * 4;
            for (int y = 0; y < rows; y++) {
                if (at + bytes > n) return false;
                memcpy(out + line * y + choff, in + at, bytes);
                at += bytes;
            }
            choff += (size_t)w * 4;
            continue;
        }
        for (int y = 0; y < rows; y += 4)
            for (int x = 0; x < w; x += 4) {
                uint16_t s[16];
                if (at + 3 > n) return false;
                if (in[at + 2] >= (13 << 2)) { // flat block (B44A)
                    uint16_t v = (uint16_t)(in[at] << 8 | in[at + 1]);
                    v = (v & 0x8000) ? (uint16_t)(v & 0x7fff) : (uint16_t)~v;
                    for (int i = 0; i < 16; i++) s[i] = v;
                    at += 3;
                } else {
                    if (at + 14 > n) return false;
                    b44_unpack14(in + at, s);
                    at += 14;
                }
                for (int yy = 0; yy < 4 && y + yy < rows; yy++)
                    for (int xx = 0; xx < 4 && x + xx < w; xx++) {
                        uint8_t* o = out + line * (y + yy) + choff + (size_t)(x + xx) * 2;
                        uint16_t v = s[yy * 4 + xx];
                        o[0] = (uint8_t)v, o[1] = (uint8_t)(v >> 8);
                    }
            }
        choff += (size_t)w * 2;
    }
    return true;
}

// --- DWAA / DWAB ---

enum { DWA_UNKNOWN = 0, DWA_LOSSY = 1, DWA_RLE = 2 };

typedef struct DwaRule {
    char suffix[64];
    int csc, scheme, type;
    bool nocase;
} DwaRule;

static float half_f(uint16_t h) { return imgr_half(h); }

static uint16_t float_to_half(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000, e = (x >> 23) & 0xff, m = x & 0x7fffff;
    if (e == 0xff) return (uint16_t)(sign | 0x7c00 | (m ? 0x200 : 0));
    int ee = (int)e - 127 + 15;
    if (ee >= 31) return (uint16_t)(sign | 0x7c00);
    if (ee <= 0) {
        if (ee < -10) return (uint16_t)sign;
        m |= 0x800000;
        int sh = 14 - ee;
        uint32_t hm = m >> sh, rem = m & ((1u << sh) - 1), halfway = 1u << (sh - 1);
        if (rem > halfway || (rem == halfway && (hm & 1))) hm++;
        return (uint16_t)(sign | hm);
    }
    uint32_t hm = m >> 13, rem = m & 0x1fff;
    uint16_t h = (uint16_t)(sign | (uint32_t)ee << 10 | hm);
    if (rem > 0x1000 || (rem == 0x1000 && (hm & 1))) h++;
    return h;
}

// The nonlinear perceptual space the lossy channels are coded in, back to linear (ImfDwaCompressor's: x^2.2 up to 1,
// above it the log curve exp(2.2 (x - 1))), as a table over every half.
static const uint16_t* dwa_to_linear(void) {
    static uint16_t tab[65536];
    static bool made;
    if (made) return tab;
    for (int i = 0; i < 65536; i++) {
        if ((i & 0x7c00) == 0x7c00) {
            tab[i] = 0;
            continue;
        }
        float f = half_f((uint16_t)i), sign = 1.0f;
        if (f < 0.0f) sign = -1.0f, f = -f;
        f = f <= 1.0f ? powf(f, 2.2f) : expf(2.2f * (f - 1.0f));
        tab[i] = float_to_half(f * sign);
    }
    made = true;
    return tab;
}

static const int ZIGZAG[64] = { 0,  1,  8,  16, 9,  2,  3,  10, 17, 24, 32, 25, 18, 11, 4,  5,  12, 19, 26, 33, 40, 48,
                                41, 34, 27, 20, 13, 6,  7,  14, 21, 28, 35, 42, 49, 56, 57, 50, 43, 36, 29, 22, 15, 23,
                                30, 37, 44, 51, 58, 59, 52, 45, 38, 31, 39, 46, 53, 60, 61, 54, 47, 55, 62, 63 };

static void idct8x8(float* d) { // orthonormal 2D inverse DCT, rows then columns
    static float cs[8][8];
    static bool made;
    if (!made) {
        for (int x = 0; x < 8; x++)
            for (int u = 0; u < 8; u++)
                cs[x][u] = (u == 0 ? 0.35355339f : 0.5f) * cosf((2.0f * x + 1.0f) * u * 3.14159265f / 16.0f);
        made = true;
    }
    float t[64];
    for (int y = 0; y < 8; y++)
        for (int x = 0; x < 8; x++) {
            float s = 0.0f;
            for (int u = 0; u < 8; u++) s += cs[x][u] * d[y * 8 + u];
            t[y * 8 + x] = s;
        }
    for (int x = 0; x < 8; x++)
        for (int y = 0; y < 8; y++) {
            float s = 0.0f;
            for (int v = 0; v < 8; v++) s += cs[y][v] * t[v * 8 + x];
            d[y * 8 + x] = s;
        }
}

// Rows of one channel of the block: where its line y starts in the raw output, its type.
typedef struct DwaChan {
    int scheme, csc, type;
    size_t off; // in a line of the raw output
    bool done;
} DwaChan;

// One LossyDctDecoder: comps 1 or 3 (a CSC set: Y'CbCr back to RGB), the shared AC stream and this decoder's DC.
static bool dwa_lossy(const int* comps, int ncomp, DwaChan* ch, uint8_t* out, size_t line, int w, int rows,
                      const uint16_t** ac, const uint16_t* ac_end, const uint16_t** dc, const uint16_t* dc_end) {
    int bx = (w + 7) / 8, by = (rows + 7) / 8;
    size_t nblocks = (size_t)bx * by;
    if (*dc + nblocks * ncomp > dc_end) return false;
    const uint16_t* dcp[3];
    for (int c = 0; c < ncomp; c++) dcp[c] = *dc + nblocks * c;
    const uint16_t* lin = dwa_to_linear();
    const uint16_t* a = *ac;
    float blk[3][64];
    for (int yb = 0; yb < by; yb++)
        for (int xb = 0; xb < bx; xb++) {
            for (int c = 0; c < ncomp; c++) {
                uint16_t z[64];
                memset(z, 0, sizeof z);
                z[0] = *dcp[c]++;
                int k = 1;
                while (k < 64) { // the AC run-length code: 0xff00 ends the block, 0xffnn skips nn zeros
                    if (a >= ac_end) return false;
                    uint16_t v = *a++;
                    if (v == 0xff00) break;
                    if ((v >> 8) == 0xff) k += v & 0xff;
                    else z[k++] = v;
                }
                for (int i = 0; i < 64; i++) blk[c][ZIGZAG[i]] = half_f(z[i]);
                idct8x8(blk[c]);
            }
            if (ncomp == 3)
                for (int i = 0; i < 64; i++) {
                    float Y = blk[0][i], cb = blk[1][i], cr = blk[2][i];
                    blk[0][i] = Y + 1.5747f * cr;
                    blk[1][i] = Y - 0.1873f * cb - 0.4682f * cr;
                    blk[2][i] = Y + 1.8556f * cb;
                }
            for (int c = 0; c < ncomp; c++) {
                const DwaChan* dch = &ch[comps[c]];
                for (int y = 0; y < 8 && yb * 8 + y < rows; y++)
                    for (int x = 0; x < 8 && xb * 8 + x < w; x++) {
                        uint16_t h = lin[float_to_half(blk[c][y * 8 + x])];
                        size_t px = (size_t)(xb * 8 + x);
                        uint8_t* o = out + line * (size_t)(yb * 8 + y) + dch->off;
                        if (dch->type == 1) {
                            o[px * 2] = (uint8_t)h, o[px * 2 + 1] = (uint8_t)(h >> 8);
                        } else {
                            float f = half_f(h);
                            uint32_t u;
                            memcpy(&u, &f, 4);
                            for (int b = 0; b < 4; b++) o[px * 4 + b] = (uint8_t)(u >> (8 * b));
                        }
                    }
            }
        }
    *ac = a;
    *dc += nblocks * ncomp;
    return true;
}

static bool rule_match(const DwaRule* r, const char* name, int type) {
    if (r->type != type) return false;
    const char* s = suffix(name);
    if (r->nocase) {
        size_t i = 0;
        for (; s[i] && r->suffix[i]; i++)
            if (tolower((unsigned char)s[i]) != tolower((unsigned char)r->suffix[i])) return false;
        return !s[i] && !r->suffix[i];
    }
    return strcmp(s, r->suffix) == 0;
}

static bool dwa_uncompress(const uint8_t* in, size_t n, const ExrPart* p, int w, int rows, uint8_t* out, size_t want) {
    if (n < 88) return false;
    uint64_t sz[11];
    for (int i = 0; i < 11; i++) sz[i] = rd64(in + 8 * i);
    uint64_t version = sz[0], unk_u = sz[1], unk_c = sz[2], ac_c = sz[3], dc_c = sz[4], rle_c = sz[5], rle_u = sz[6];
    uint64_t rle_raw = sz[7], ac_count = sz[8], dc_count = sz[9], ac_comp = sz[10];
    size_t at = 88;
    DwaRule rules[64];
    int nrules = 0;
    if (version >= 2) {
        if (at + 2 > n) return false;
        size_t rs = (size_t)(in[at] | in[at + 1] << 8);
        if (rs < 2 || at + rs > n) return false;
        size_t end = at + rs;
        at += 2;
        while (at < end && nrules < 64) {
            DwaRule* r = &rules[nrules++];
            size_t l = strnlen((const char*)in + at, end - at);
            if (at + l + 3 > end) return false;
            snprintf(r->suffix, sizeof r->suffix, "%s", (const char*)in + at);
            at += l + 1;
            unsigned v = in[at++];
            r->csc = (int)(v >> 4) - 1;
            r->scheme = (int)((v >> 2) & 3);
            r->nocase = (v & 1) != 0;
            r->type = in[at++];
        }
        at = end;
    } else { // the legacy rules (version 1)
        static const struct { const char* s; int csc, scheme; } L[] = {
            { "R", 0, DWA_LOSSY }, { "R", 0, DWA_LOSSY }, { "Red", 0, DWA_LOSSY }, { "G", 1, DWA_LOSSY },
            { "Green", 1, DWA_LOSSY }, { "B", 2, DWA_LOSSY }, { "Blue", 2, DWA_LOSSY }, { "Y", -1, DWA_LOSSY },
            { "BY", -1, DWA_LOSSY }, { "RY", -1, DWA_LOSSY }, { "A", -1, DWA_RLE },
        };
        for (size_t i = 0; i < sizeof L / sizeof L[0]; i++)
            for (int t = 1; t <= 2; t++) {
                DwaRule* r = &rules[nrules++];
                snprintf(r->suffix, sizeof r->suffix, "%s", L[i].s);
                r->csc = L[i].csc, r->scheme = L[i].scheme, r->type = t, r->nocase = true;
            }
    }
    if (unk_c > n - at || ac_c > n - at - unk_c || dc_c > n - at - unk_c - ac_c || rle_c > n - at - unk_c - ac_c - dc_c)
        return false;
    const uint8_t* unk_src = in + at;
    const uint8_t* ac_src = unk_src + unk_c;
    const uint8_t* dc_src = ac_src + ac_c;
    const uint8_t* rle_src = dc_src + dc_c;
    if (unk_u > want * 2 || ac_count > want * 2 + 64 || dc_count > want + 64 || rle_raw > want * 2 || rle_u > rle_raw * 2 + 1024)
        return false;
    uint8_t* unk = malloc((size_t)unk_u + 1);
    uint16_t* ac = malloc(sizeof(uint16_t) * (size_t)(ac_count + 1));
    uint16_t* dc = malloc(sizeof(uint16_t) * (size_t)(dc_count + 1));
    uint8_t* rle_tmp = malloc((size_t)rle_u + 1);
    uint8_t* rle = malloc((size_t)rle_raw + 1);
    uint8_t* dc_tmp = malloc((size_t)dc_count * 2 + 1);
    bool ok = unk && ac && dc && rle_tmp && rle && dc_tmp;
    if (ok && unk_c) ok = imgr_inflate(unk_src, (size_t)unk_c, unk, (size_t)unk_u);
    if (ok && ac_c) {
        if (ac_comp == 0) ok = exr_huf_uncompress(ac_src, (size_t)ac_c, ac, (int)ac_count);
        else {
            ok = imgr_inflate(ac_src, (size_t)ac_c, (uint8_t*)ac, (size_t)ac_count * 2);
            for (uint64_t i = 0; ok && i < ac_count; i++) { // little endian words
                const uint8_t* b = (const uint8_t*)ac + i * 2;
                ac[i] = (uint16_t)(b[0] | b[1] << 8);
            }
        }
    }
    if (ok && dc_c) {
        ok = imgr_inflate(dc_src, (size_t)dc_c, dc_tmp, (size_t)dc_count * 2);
        if (ok) {
            uint8_t* t2 = malloc((size_t)dc_count * 2 + 1);
            ok = t2 != NULL;
            if (ok) {
                exr_unpredict(dc_tmp, (size_t)dc_count * 2, t2);
                for (uint64_t i = 0; i < dc_count; i++) dc[i] = (uint16_t)(t2[i * 2] | t2[i * 2 + 1] << 8);
                free(t2);
            }
        }
    }
    if (ok && rle_c) {
        ok = imgr_inflate(rle_src, (size_t)rle_c, rle_tmp, (size_t)rle_u) && exr_unrle(rle_tmp, (size_t)rle_u, rle, (size_t)rle_raw);
    }
    // the channels' schemes and their place in a line
    DwaChan ch[EXR_MAX_CH];
    size_t line = 0;
    for (int c = 0; c < p->nch; c++) {
        ch[c].scheme = DWA_UNKNOWN, ch[c].csc = -1, ch[c].type = p->ch[c].type, ch[c].off = line, ch[c].done = false;
        for (int r = 0; r < nrules; r++)
            if (rule_match(&rules[r], p->ch[c].name, p->ch[c].type)) ch[c].scheme = rules[r].scheme, ch[c].csc = rules[r].csc;
        line += (size_t)w * type_bytes(p->ch[c].type);
    }
    if (ok && line * rows > want) ok = false;
    const uint16_t* acp = ac;
    const uint16_t* dcp = dc;
    // 1. the CSC sets (R, G, B of a prefix), then the other lossy channels one by one, in channel order
    for (int c = 0; ok && c < p->nch; c++) {
        if (ch[c].scheme != DWA_LOSSY || ch[c].csc < 0 || ch[c].done) continue;
        int set[3] = { -1, -1, -1 };
        for (int e = 0; e < p->nch; e++)
            if (ch[e].scheme == DWA_LOSSY && ch[e].csc >= 0 && ch[e].csc < 3 && !ch[e].done && same_prefix(p->ch[e].name, p->ch[c].name))
                set[ch[e].csc] = e;
        if (set[0] < 0 || set[1] < 0 || set[2] < 0) continue;
        ok = dwa_lossy(set, 3, ch, out, line, w, rows, &acp, ac + ac_count, &dcp, dc + dc_count);
        for (int k = 0; k < 3; k++) ch[set[k]].done = true;
    }
    for (int c = 0; ok && c < p->nch; c++) {
        if (ch[c].scheme != DWA_LOSSY || ch[c].done) continue;
        int one[1] = { c };
        ok = dwa_lossy(one, 1, ch, out, line, w, rows, &acp, ac + ac_count, &dcp, dc + dc_count);
        ch[c].done = true;
    }
    // 2. the run-length channels: per channel, each byte of the samples in a plane of its own
    size_t rat = 0;
    for (int c = 0; ok && c < p->nch; c++) {
        if (ch[c].scheme != DWA_RLE) continue;
        int tb = type_bytes(ch[c].type);
        size_t plane = (size_t)w * rows;
        if (rat + plane * tb > rle_raw) {
            ok = false;
            break;
        }
        for (int y = 0; y < rows; y++)
            for (int x = 0; x < w; x++)
                for (int b = 0; b < tb; b++)
                    out[line * y + ch[c].off + (size_t)x * tb + b] = rle[rat + plane * b + (size_t)y * w + x];
        rat += plane * tb;
    }
    // 3. the others: zipped, line by line in channel order
    size_t uat = 0;
    for (int y = 0; ok && y < rows; y++)
        for (int c = 0; c < p->nch; c++) {
            if (ch[c].scheme != DWA_UNKNOWN) continue;
            size_t bytes = (size_t)w * type_bytes(ch[c].type);
            if (uat + bytes > unk_u) {
                ok = false;
                break;
            }
            memcpy(out + line * y + ch[c].off, unk + uat, bytes);
            uat += bytes;
        }
    free(unk);
    free(ac);
    free(dc);
    free(rle_tmp);
    free(rle);
    free(dc_tmp);
    return ok;
}

// --- Blocks ---

static int block_lines(int comp) {
    switch (comp) {
    case C_ZIP: case C_PXR24: return 16;
    case C_PIZ: case C_B44: case C_B44A: case C_DWAA: return 32;
    case C_DWAB: return 256;
    default: return 1;
    }
}

// One chunk's data (w x rows of the part's channels) into the raw layout: per line, each channel's samples.
static bool decode_block(const ExrPart* p, const uint8_t* src, size_t len, int w, int rows, uint8_t* raw, uint8_t* tmp,
                         size_t want) {
    if (len == want) {
        memcpy(raw, src, want);
        return true;
    }
    switch (p->comp) {
    case C_RLE:
        if (!exr_unrle(src, len, tmp, want)) return false;
        exr_unpredict(tmp, want, raw);
        return true;
    case C_ZIPS: case C_ZIP:
        if (!imgr_inflate(src, len, tmp, want)) return false;
        exr_unpredict(tmp, want, raw);
        return true;
    case C_PIZ: {
        int words[EXR_MAX_CH];
        for (int c = 0; c < p->nch; c++) words[c] = type_bytes(p->ch[c].type) / 2;
        return exr_piz_uncompress(src, len, words, p->nch, w, rows, raw, want);
    }
    case C_PXR24: return pxr24_uncompress(src, len, p, w, rows, raw, want);
    case C_B44: case C_B44A: return b44_uncompress(src, len, p, w, rows, raw, want);
    case C_DWAA: case C_DWAB: return dwa_uncompress(src, len, p, w, rows, raw, want);
    default: return false;
    }
}

// The picture's channels of a raw block into the output.
static void store_block(const ExrPart* p, const uint8_t* raw, int bw, int rows, int x0, int y0, const int pick[4], bool gray,
                        float* out, int W, int H) {
    size_t line = 0;
    for (int c = 0; c < p->nch; c++) line += (size_t)bw * type_bytes(p->ch[c].type);
    for (int r = 0; r < rows; r++) {
        int oy = y0 + r;
        if (oy < 0 || oy >= H) continue;
        const uint8_t* l = raw + line * r;
        size_t at = 0;
        for (int c = 0; c < p->nch; c++) {
            int tb = type_bytes(p->ch[c].type);
            int k = -1;
            for (int j = 0; j < 4; j++)
                if (pick[j] == c) k = j;
            if (k >= 0)
                for (int x = 0; x < bw; x++) {
                    int ox = x0 + x;
                    if (ox < 0 || ox >= W) continue;
                    const uint8_t* s = l + at + (size_t)x * tb;
                    float v;
                    if (p->ch[c].type == 1) v = imgr_half((uint16_t)(s[0] | s[1] << 8));
                    else if (p->ch[c].type == 2) {
                        uint32_t u = rd32(s);
                        memcpy(&v, &u, 4);
                    } else v = (float)rd32(s);
                    float* o = out + ((size_t)oy * W + ox) * 4;
                    if (gray && k == 0) o[0] = o[1] = o[2] = v;
                    else o[k] = v;
                }
            at += (size_t)bw * tb;
        }
    }
}

bool image_decode_exr(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (n < 8 || rd32(d) != 20000630u) goto bad;
    uint32_t flags = rd32(d + 4);
    bool multi = (flags & 0x1000) != 0;
    if (flags & 0x800) {
        imgr_err(err, cap, N_("OpenEXR profundo (deep) não é suportado."));
        return false;
    }
    ExrPart* parts = malloc(sizeof(ExrPart) * 16);
    if (!parts) goto bad;
    int nparts = 0;
    size_t p = 8;
    if (!multi) {
        if (!read_header(d, n, &p, &parts[0], err, cap)) goto bad_parts;
        if (flags & 0x200) parts[0].tiled = true;
        nparts = 1;
    } else {
        while (p < n && d[p] && nparts < 16) {
            if (!read_header(d, n, &p, &parts[nparts], err, cap)) goto bad_parts;
            nparts++;
        }
        p++; // the empty header that ends the list
    }
    if (!nparts) goto bad_parts;
    // the offset tables (one per part), each part's chunk count
    uint64_t counts[16];
    const uint8_t* tables[16];
    for (int i = 0; i < nparts; i++) {
        ExrPart* q = &parts[i];
        int w = q->dw[2] - q->dw[0] + 1, h = q->dw[3] - q->dw[1] + 1;
        if (w <= 0 || h <= 0) goto bad_parts;
        if (q->chunks) counts[i] = q->chunks;
        else if (q->tiled) {
            if (q->tw <= 0 || q->th <= 0) goto bad_parts;
            uint64_t total = 0; // every level's tiles (the table covers them all)
            int lw = w, lh = h;
            for (int lv = 0; lv < 32; lv++) {
                total += (uint64_t)((lw + q->tw - 1) / q->tw) * ((lh + q->th - 1) / q->th);
                if (q->level_mode == 0 || (lw == 1 && lh == 1)) break;
                lw = lw > 1 ? lw / 2 : 1, lh = lh > 1 ? lh / 2 : 1; // rounding down (Blender never writes these)
            }
            counts[i] = total;
        } else counts[i] = (uint64_t)((h + block_lines(q->comp) - 1) / block_lines(q->comp));
        if (p + counts[i] * 8 > n) goto bad_parts;
        tables[i] = d + p;
        p += (size_t)counts[i] * 8;
    }
    int best = 0, best_score = -1, pick[4] = { -1, -1, -1, -1 };
    bool gray = false;
    for (int i = 0; i < nparts; i++) {
        int k[4];
        bool g = false;
        int sc = pick_channels(&parts[i], k, &g);
        if (sc > best_score) best_score = sc, best = i, memcpy(pick, k, sizeof k), gray = g;
    }
    ExrPart* q = &parts[best];
    for (int c = 0; c < q->nch; c++)
        if (q->ch[c].xs != 1 || q->ch[c].ys != 1) {
            imgr_err(err, cap, N_("OpenEXR com canais subamostrados não é suportado."));
            free(parts);
            return false;
        }
    if (q->comp > C_DWAB) {
        imgr_err(err, cap, N_("Compressão do OpenEXR não suportada."));
        free(parts);
        return false;
    }
    int W = q->dw[2] - q->dw[0] + 1, H = q->dw[3] - q->dw[1] + 1;
    if (!imgr_allocf(out, W, H, err, cap)) {
        free(parts);
        return false;
    }
    for (size_t i = 0; i < (size_t)W * H; i++) out->rgbaf[i * 4 + 3] = 1.0f;
    int bw = q->tiled ? q->tw : W, bh = q->tiled ? q->th : block_lines(q->comp);
    size_t px_bytes = 0;
    for (int c = 0; c < q->nch; c++) px_bytes += (size_t)type_bytes(q->ch[c].type);
    size_t cap_bytes = px_bytes * bw * bh;
    uint8_t* raw = malloc(cap_bytes + 64);
    uint8_t* tmp = malloc(cap_bytes + 64);
    if (!raw || !tmp) {
        free(raw);
        free(tmp);
        free(parts);
        image_decoded_free(out);
        imgr_err(err, cap, N_("Memória insuficiente para a imagem."));
        return false;
    }
    int tiles_x = q->tiled ? (W + q->tw - 1) / q->tw : 1, tiles_y = q->tiled ? (H + q->th - 1) / q->th : 0;
    uint64_t use = q->tiled ? (uint64_t)tiles_x * tiles_y : counts[best];
    for (uint64_t b = 0; b < use && b < counts[best]; b++) {
        uint64_t off = rd64(tables[best] + 8 * b);
        size_t at = (size_t)off;
        if (off >= n) goto bad_all;
        if (multi) at += 4; // the part number
        int x0 = 0, y0, rows, cols = W;
        size_t len;
        if (q->tiled) {
            if (at + 20 > n) goto bad_all;
            int tx = (int)rd32(d + at), ty = (int)rd32(d + at + 4), lx = (int)rd32(d + at + 8), ly = (int)rd32(d + at + 12);
            len = rd32(d + at + 16);
            at += 20;
            if (lx != 0 || ly != 0) continue; // a smaller level
            x0 = tx * q->tw, y0 = ty * q->th;
            cols = W - x0 < q->tw ? W - x0 : q->tw;
            rows = H - y0 < q->th ? H - y0 : q->th;
            if (cols <= 0 || rows <= 0) goto bad_all;
        } else {
            if (at + 8 > n) goto bad_all;
            y0 = (int)rd32(d + at) - q->dw[1];
            len = rd32(d + at + 4);
            at += 8;
            rows = H - y0 < bh ? H - y0 : bh;
            if (y0 < 0 || y0 >= H) goto bad_all;
        }
        if (len > n - at) goto bad_all;
        size_t want = px_bytes * cols * rows;
        if (!decode_block(q, d + at, len, cols, rows, raw, tmp, want)) goto bad_all;
        store_block(q, raw, cols, rows, x0, y0, pick, gray, out->rgbaf, W, H);
    }
    free(raw);
    free(tmp);
    free(parts);
    return true;
bad_all:
    free(raw);
    free(tmp);
    image_decoded_free(out);
bad_parts:
    free(parts);
bad:
    if (err && cap && !err[0]) imgr_err(err, cap, N_("Arquivo OpenEXR danificado."));
    return false;
}

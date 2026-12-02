// Float images: Radiance .hdr (flat and RLE scanlines) and OpenEXR (single-part scanline files: half, float and uint
// channels; compressions none, RLE, ZIPS, ZIP and PIZ, the decoders of ImfRleCompressor / ImfZip / ImfPizCompressor,
// ImfHuf and ImfWav), read into RGBA floats, top row first. The renderers keep them as Radiance RGBE texels
// (KIMG_FORMAT_RGBE): 8-bit mantissas with a shared exponent, ~0.4% steps, the precision of an .hdr file.
#include "image_hdr.h"
#include "image_read.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_fbx_internal.h"
#include "platform.h"

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", TR(msg));
}

bool image_bytes_are_hdr(const uint8_t* d, size_t n) {
    if (n >= 4 && d[0] == 0x76 && d[1] == 0x2f && d[2] == 0x31 && d[3] == 0x01) return true; // OpenEXR
    return n >= 2 && d[0] == '#' && d[1] == '?';                                              // #?RADIANCE / #?RGBE
}

uint32_t rgbe_from_float(float r, float g, float b) {
    r = r > 0.0f ? r : 0.0f; // also NaN
    g = g > 0.0f ? g : 0.0f;
    b = b > 0.0f ? b : 0.0f;
    float m = r > g ? r : g;
    m = m > b ? m : b;
    if (!(m >= 1e-32f)) return 0;
    if (m > 1e38f) {
        r = r < 1e38f ? r : 1e38f, g = g < 1e38f ? g : 1e38f, b = b < 1e38f ? b : 1e38f;
        m = 1e38f;
    }
    int e;
    float f = frexpf(m, &e) * 256.0f / m; // m * f in [128, 256)
    uint32_t ir = (uint32_t)(r * f), ig = (uint32_t)(g * f), ib = (uint32_t)(b * f);
    if (ir > 255) ir = 255;
    if (ig > 255) ig = 255;
    if (ib > 255) ib = 255;
    return ir | ig << 8 | ib << 16 | (uint32_t)(e + 128) << 24;
}

// --- Radiance .hdr -------------------------------------------------------------------------------

static float* read_radiance(const uint8_t* d, size_t n, int* width, int* height, char* err, size_t cap) {
    size_t p = 0;
    bool rgbe = false;
    for (;;) { // header lines up to an empty one
        size_t s = p;
        while (p < n && d[p] != '\n') p++;
        if (p >= n) {
            set_err(err, cap, N_("Arquivo .hdr truncado."));
            return NULL;
        }
        size_t len = p - s;
        p++;
        if (len == 0) break;
        if (len >= 23 && memcmp(d + s, "FORMAT=32-bit_rle_rgbe", 22) == 0) rgbe = true;
        if (len >= 23 && memcmp(d + s, "FORMAT=32-bit_rle_xyze", 22) == 0) {
            set_err(err, cap, N_("Arquivo .hdr em XYZ não é suportado."));
            return NULL;
        }
    }
    (void)rgbe;
    char res[64];
    size_t s = p;
    while (p < n && d[p] != '\n' && p - s < sizeof res - 1) p++;
    memcpy(res, d + s, p - s);
    res[p - s] = '\0';
    p++;
    char ya, xa;
    int h = 0, w = 0;
    char ys, xs;
    if (sscanf(res, "%c%c %d %c%c %d", &ys, &ya, &h, &xs, &xa, &w) != 6 || ya != 'Y' || xa != 'X' || w <= 0 || h <= 0 ||
        w > 65536 || h > 65536) {
        set_err(err, cap, N_("Resolução do .hdr não suportada."));
        return NULL;
    }
    bool flip_y = ys == '+', flip_x = xs == '-';
    float* out = malloc(sizeof(float) * 4 * (size_t)w * h);
    uint8_t* line = malloc((size_t)w * 4);
    if (!out || !line) {
        free(out);
        free(line);
        set_err(err, cap, N_("Memória insuficiente para a imagem."));
        return NULL;
    }
    for (int y = 0; y < h; y++) {
        if (w >= 8 && w < 32768 && p + 4 <= n && d[p] == 2 && d[p + 1] == 2 && ((d[p + 2] << 8) | d[p + 3]) == w) {
            p += 4; // new RLE: each channel by runs
            for (int c = 0; c < 4; c++) {
                int x = 0;
                while (x < w) {
                    if (p >= n) goto truncated;
                    int k = d[p++];
                    if (k > 128) {
                        k -= 128;
                        if (p >= n || x + k > w) goto truncated;
                        uint8_t v = d[p++];
                        for (int i = 0; i < k; i++) line[(x++) * 4 + c] = v;
                    } else {
                        if (k == 0 || p + (size_t)k > n || x + k > w) goto truncated;
                        for (int i = 0; i < k; i++) line[(x++) * 4 + c] = d[p++];
                    }
                }
            }
        } else { // flat pixels (with the old format's 1,1,1 runs)
            int x = 0, shift = 0;
            while (x < w) {
                if (p + 4 > n) goto truncated;
                const uint8_t* q = d + p;
                p += 4;
                if (q[0] == 1 && q[1] == 1 && q[2] == 1 && x > 0) {
                    int k = q[3] << shift;
                    if (x + k > w) goto truncated;
                    for (int i = 0; i < k; i++, x++) memcpy(line + x * 4, line + (x - 1) * 4, 4);
                    shift += 8;
                } else {
                    memcpy(line + (x++) * 4, q, 4);
                    shift = 0;
                }
            }
        }
        int row = flip_y ? h - 1 - y : y;
        for (int x = 0; x < w; x++) {
            const uint8_t* q = line + x * 4;
            float* o = out + ((size_t)row * w + (flip_x ? w - 1 - x : x)) * 4;
            float f = q[3] ? ldexpf(1.0f, (int)q[3] - (128 + 8)) : 0.0f;
            o[0] = q[0] * f; // as OpenImageIO (Blender 5.1 and Cycles read Radiance through it): no half step
            o[1] = q[1] * f;
            o[2] = q[2] * f;
            o[3] = 1.0f;
        }
    }
    free(line);
    *width = w;
    *height = h;
    return out;
truncated:
    free(line);
    free(out);
    set_err(err, cap, N_("Arquivo .hdr truncado."));
    return NULL;
}

// --- OpenEXR -------------------------------------------------------------------------------------

static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

// Undoes ImfZip's predictor and the byte reordering (both halves interleaved).
void exr_unpredict(uint8_t* t, size_t n, uint8_t* out) {
    for (size_t i = 1; i < n; i++) t[i] = (uint8_t)(t[i - 1] + t[i] - 128);
    const uint8_t* t1 = t;
    const uint8_t* t2 = t + (n + 1) / 2;
    for (size_t i = 0; i < n; i++) out[i] = (i & 1) ? *t2++ : *t1++;
}

bool exr_unrle(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t o = 0, i = 0;
    while (i < n) {
        int c = (int8_t)in[i++];
        if (c < 0) {
            size_t k = (size_t)-c;
            if (i + k > n || o + k > cap) return false;
            memcpy(out + o, in + i, k);
            i += k;
            o += k;
        } else {
            size_t k = (size_t)c + 1;
            if (i >= n || o + k > cap) return false;
            memset(out + o, in[i++], k);
            o += k;
        }
    }
    return o == cap;
}

// --- PIZ: Huffman (ImfHuf) ---
#define HUF_ENCBITS 16
#define HUF_DECBITS 14
#define HUF_ENCSIZE ((1 << HUF_ENCBITS) + 1)
#define HUF_DECSIZE (1 << HUF_DECBITS)
#define HUF_DECMASK (HUF_DECSIZE - 1)
#define SHORT_ZEROCODE_RUN 59
#define LONG_ZEROCODE_RUN 63
#define SHORTEST_LONG_RUN (2 + LONG_ZEROCODE_RUN - SHORT_ZEROCODE_RUN)

typedef struct HufDec {
    int len, lit;
    int* p; // long codes: their symbols (lit of them)
} HufDec;

static void huf_canonical(uint64_t* hcode) {
    uint64_t n[59] = { 0 };
    for (int i = 0; i < HUF_ENCSIZE; i++) n[hcode[i]]++;
    uint64_t c = 0;
    for (int i = 58; i > 0; i--) {
        uint64_t nc = (c + n[i]) >> 1;
        n[i] = c;
        c = nc;
    }
    for (int i = 0; i < HUF_ENCSIZE; i++) {
        int l = (int)hcode[i];
        if (l > 0) hcode[i] = (uint64_t)l | (n[l]++ << 6);
    }
}

static bool huf_get_bits(int nb, uint64_t* c, int* lc, const uint8_t** in, const uint8_t* end, int* out) {
    while (*lc < nb) {
        if (*in >= end) return false;
        *c = (*c << 8) | *(*in)++;
        *lc += 8;
    }
    *lc -= nb;
    *out = (int)((*c >> *lc) & ((1u << nb) - 1));
    return true;
}

static bool huf_unpack_table(const uint8_t** in, const uint8_t* end, int im, int iM, uint64_t* hcode) {
    uint64_t c = 0;
    int lc = 0;
    for (; im <= iM; im++) {
        int l;
        if (!huf_get_bits(6, &c, &lc, in, end, &l)) return false;
        hcode[im] = (uint64_t)l;
        if (l == LONG_ZEROCODE_RUN) {
            int z;
            if (!huf_get_bits(8, &c, &lc, in, end, &z)) return false;
            z += SHORTEST_LONG_RUN;
            if (im + z > iM + 1) return false;
            while (z--) hcode[im++] = 0;
            im--;
        } else if (l >= SHORT_ZEROCODE_RUN) {
            int z = l - SHORT_ZEROCODE_RUN + 2;
            if (im + z > iM + 1) return false;
            while (z--) hcode[im++] = 0;
            im--;
        }
    }
    huf_canonical(hcode);
    return true;
}

static bool huf_build_dec(const uint64_t* hcode, int im, int iM, HufDec* dec) {
    for (; im <= iM; im++) {
        uint64_t c = hcode[im] >> 6;
        int l = (int)(hcode[im] & 63);
        if (c >> l) return false;
        if (l > HUF_DECBITS) {
            HufDec* pl = dec + (c >> (l - HUF_DECBITS));
            if (pl->len) return false;
            int* np = realloc(pl->p, sizeof(int) * (size_t)(pl->lit + 1));
            if (!np) return false;
            pl->p = np;
            pl->p[pl->lit++] = im;
        } else if (l) {
            HufDec* pl = dec + (c << (HUF_DECBITS - l));
            for (uint64_t i = (uint64_t)1 << (HUF_DECBITS - l); i > 0; i--, pl++) {
                if (pl->len || pl->p) return false;
                pl->len = l;
                pl->lit = im;
            }
        }
    }
    return true;
}

static bool huf_put(int po, int rlc, uint64_t* c, int* lc, const uint8_t** in, const uint8_t* end, uint16_t** out,
                    uint16_t* ob, uint16_t* oe) {
    if (po == rlc) {
        if (*lc < 8) {
            if (*in >= end) return false;
            *c = (*c << 8) | *(*in)++;
            *lc += 8;
        }
        *lc -= 8;
        int cs = (int)((*c >> *lc) & 255);
        if (*out + cs > oe || *out - 1 < ob) return false;
        uint16_t s = (*out)[-1];
        while (cs-- > 0) *(*out)++ = s;
    } else {
        if (*out >= oe) return false;
        *(*out)++ = (uint16_t)po;
    }
    return true;
}

static bool huf_decode(const uint64_t* hcode, const HufDec* dec, const uint8_t* in, int nbits, int rlc, int no,
                       uint16_t* out) {
    uint64_t c = 0;
    int lc = 0;
    uint16_t *ob = out, *oe = out + no;
    const uint8_t* ie = in + (nbits + 7) / 8;
    while (in < ie) {
        c = (c << 8) | *in++;
        lc += 8;
        while (lc >= HUF_DECBITS) {
            const HufDec* pl = dec + ((c >> (lc - HUF_DECBITS)) & HUF_DECMASK);
            if (pl->len) {
                lc -= pl->len;
                if (!huf_put(pl->lit, rlc, &c, &lc, &in, ie, &out, ob, oe)) return false;
            } else {
                if (!pl->p) return false;
                int j;
                for (j = 0; j < pl->lit; j++) {
                    int l = (int)(hcode[pl->p[j]] & 63);
                    while (lc < l && in < ie) {
                        c = (c << 8) | *in++;
                        lc += 8;
                    }
                    if (lc >= l && (hcode[pl->p[j]] >> 6) == ((c >> (lc - l)) & (((uint64_t)1 << l) - 1))) {
                        lc -= l;
                        if (!huf_put(pl->p[j], rlc, &c, &lc, &in, ie, &out, ob, oe)) return false;
                        break;
                    }
                }
                if (j == pl->lit) return false;
            }
        }
    }
    int i = (8 - nbits) & 7;
    c >>= i;
    lc -= i;
    while (lc > 0) {
        const HufDec* pl = dec + ((c << (HUF_DECBITS - lc)) & HUF_DECMASK);
        if (!pl->len) return false;
        lc -= pl->len;
        if (!huf_put(pl->lit, rlc, &c, &lc, &in, ie, &out, ob, oe)) return false;
    }
    return out - ob == no;
}

bool exr_huf_uncompress(const uint8_t* in, size_t n, uint16_t* raw, int nraw) {
    if (n < 20) return false;
    int im = (int)rd32(in), iM = (int)rd32(in + 4), nbits = (int)rd32(in + 12);
    if (im < 0 || im >= HUF_ENCSIZE || iM < 0 || iM >= HUF_ENCSIZE || nbits < 0) return false;
    const uint8_t* p = in + 20;
    const uint8_t* end = in + n;
    uint64_t* hcode = calloc(HUF_ENCSIZE, sizeof *hcode);
    HufDec* dec = calloc(HUF_DECSIZE, sizeof *dec);
    bool ok = hcode && dec && huf_unpack_table(&p, end, im, iM, hcode) && (size_t)(end - p) * 8 >= (size_t)nbits &&
              huf_build_dec(hcode, im, iM, dec) && huf_decode(hcode, dec, p, nbits, iM, nraw, raw);
    for (int i = 0; dec && i < HUF_DECSIZE; i++) free(dec[i].p);
    free(dec);
    free(hcode);
    return ok;
}

// --- PIZ: wavelet (ImfWav) ---
static void wdec14(uint16_t l, uint16_t h, uint16_t* a, uint16_t* b) {
    int16_t ls = (int16_t)l, hs = (int16_t)h;
    int hi = hs, ai = ls + (hi & 1) + (hi >> 1);
    *a = (uint16_t)(int16_t)ai;
    *b = (uint16_t)(int16_t)(ai - hi);
}

static void wdec16(uint16_t l, uint16_t h, uint16_t* a, uint16_t* b) {
    int m = l, d = h, bb = (m - (d >> 1)) & 0xffff, aa = (d + bb - 0x8000) & 0xffff;
    *b = (uint16_t)bb;
    *a = (uint16_t)aa;
}

static void wdec(bool w14, uint16_t l, uint16_t h, uint16_t* a, uint16_t* b) {
    uint16_t x, y;
    if (w14) wdec14(l, h, &x, &y);
    else wdec16(l, h, &x, &y);
    *a = x;
    *b = y;
}

static void wav2_decode(uint16_t* in, int nx, int ox, int ny, int oy, uint16_t mx) {
    bool w14 = mx < (1 << 14);
    int n = nx > ny ? ny : nx, p = 1, p2;
    while (p <= n) p <<= 1;
    p >>= 1;
    p2 = p;
    p >>= 1;
    while (p >= 1) {
        uint16_t* py = in;
        uint16_t* ey = in + oy * (ny - p2);
        int oy1 = oy * p, oy2 = oy * p2, ox1 = ox * p, ox2 = ox * p2;
        uint16_t i00, i01, i10, i11;
        for (; py <= ey; py += oy2) {
            uint16_t* px = py;
            uint16_t* ex = py + ox * (nx - p2);
            for (; px <= ex; px += ox2) {
                uint16_t *p01 = px + ox1, *p10 = px + oy1, *p11 = p10 + ox1;
                wdec(w14, *px, *p10, &i00, &i10);
                wdec(w14, *p01, *p11, &i01, &i11);
                wdec(w14, i00, i01, px, p01);
                wdec(w14, i10, i11, p10, p11);
            }
            if (nx & p) {
                uint16_t* p10 = px + oy1;
                wdec(w14, *px, *p10, &i00, p10);
                *px = i00;
            }
        }
        if (ny & p) {
            uint16_t* px = py;
            uint16_t* ex = py + ox * (nx - p2);
            for (; px <= ex; px += ox2) {
                uint16_t* p01 = px + ox1;
                wdec(w14, *px, *p01, &i00, p01);
                *px = i00;
            }
        }
        p2 = p;
        p >>= 1;
    }
}

// ImfPizCompressor::uncompress of one block of rows: the scanlines (channels one after the other in each line, as in
// the file) into out (bytes).
bool exr_piz_uncompress(const uint8_t* in, size_t n, const int* words, int nchan, int w, int rows, uint8_t* out,
                           size_t out_len) {
    if (n < 4) return false;
    int minnz = in[0] | in[1] << 8, maxnz = in[2] | in[3] << 8;
    size_t p = 4;
    uint8_t* bitmap = calloc(8192, 1);
    uint16_t* lut = malloc(sizeof(uint16_t) * 65536);
    size_t nwords = out_len / 2;
    uint16_t* tmp = malloc(sizeof(uint16_t) * (nwords ? nwords : 1));
    bool ok = bitmap && lut && tmp;
    if (ok && minnz <= maxnz) {
        if (maxnz >= 8192 || p + (size_t)(maxnz - minnz + 1) > n) ok = false;
        else memcpy(bitmap + minnz, in + p, (size_t)(maxnz - minnz + 1));
        p += (size_t)(maxnz - minnz + 1);
    }
    int maxv = 0;
    if (ok) {
        int k = 0;
        for (int i = 0; i < 65536; i++)
            if (i == 0 || (bitmap[i >> 3] & (1 << (i & 7)))) lut[k++] = (uint16_t)i;
        maxv = k - 1;
        while (k < 65536) lut[k++] = 0;
    }
    if (ok && p + 4 <= n) {
        size_t len = rd32(in + p);
        p += 4;
        ok = len <= n - p && exr_huf_uncompress(in + p, len, tmp, (int)nwords);
    } else {
        ok = false;
    }
    if (ok) {
        size_t at = 0;
        for (int c = 0; c < nchan; c++) { // channels in blocks: all the rows of a channel together
            for (int j = 0; j < words[c]; j++) wav2_decode(tmp + at + j, w, words[c], rows, w * words[c], (uint16_t)maxv);
            at += (size_t)w * rows * words[c];
        }
        for (size_t i = 0; i < nwords; i++) tmp[i] = lut[tmp[i]];
        size_t chan_at[64];
        size_t a = 0;
        for (int c = 0; c < nchan && c < 64; c++) {
            chan_at[c] = a;
            a += (size_t)w * rows * words[c];
        }
        uint8_t* o = out;
        for (int y = 0; y < rows; y++)
            for (int c = 0; c < nchan && c < 64; c++) {
                size_t k = (size_t)w * words[c];
                for (size_t i = 0; i < k; i++) {
                    uint16_t v = tmp[chan_at[c] + i];
                    *o++ = (uint8_t)(v & 255);
                    *o++ = (uint8_t)(v >> 8);
                }
                chan_at[c] += k;
            }
    }
    free(bitmap);
    free(lut);
    free(tmp);
    return ok;
}

static float* read_exr(const uint8_t* d, size_t n, int* width, int* height, char* err, size_t cap) {
    ImageDecoded img;
    if (!image_decode_exr(d, n, &img, err, cap)) return NULL;
    *width = img.w;
    *height = img.h;
    return img.rgbaf;
}

float* hdr_decode_rgba(const uint8_t* data, size_t len, int* width, int* height, char* err, size_t err_cap) {
    if (len >= 4 && data[0] == 0x76 && data[1] == 0x2f && data[2] == 0x31 && data[3] == 0x01)
        return read_exr(data, len, width, height, err, err_cap);
    return read_radiance(data, len, width, height, err, err_cap);
}

static uint8_t* read_whole(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    uint8_t* buf = NULL;
    size_t n = 0, cap = 0;
    for (;;) { // in blocks: a large fread can come back short on virtual file systems
        if (n + (1u << 24) > cap) {
            cap = cap ? cap * 2 : (1u << 24);
            uint8_t* nb = realloc(buf, cap);
            if (!nb) {
                free(buf);
                fclose(f);
                return NULL;
            }
            buf = nb;
        }
        size_t r = fread(buf + n, 1, cap - n, f);
        n += r;
        if (r == 0) break;
    }
    fclose(f);
    *len = n;
    return buf;
}

float* hdr_read_rgba(const char* path_utf8, int* width, int* height, char* err, size_t err_cap) {
    size_t len = 0;
    uint8_t* data = read_whole(path_utf8, &len);
    if (!data) {
        set_err(err, err_cap, N_("Não foi possível ler o arquivo."));
        return NULL;
    }
    float* r = hdr_decode_rgba(data, len, width, height, err, err_cap);
    free(data);
    return r;
}

bool hdr_write_radiance(const char* path_utf8, const float* rgba, int w, int h) {
    size_t cap = 128 + (size_t)w * h * 4;
    uint8_t* b = malloc(cap);
    if (!b) return false;
    int n = snprintf((char*)b, 128, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n", h, w);
    size_t at = (size_t)n;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const float* c = rgba + ((size_t)y * w + x) * 4;
            uint32_t v = rgbe_from_float(c[0], c[1], c[2]);
            b[at++] = (uint8_t)v, b[at++] = (uint8_t)(v >> 8), b[at++] = (uint8_t)(v >> 16), b[at++] = (uint8_t)(v >> 24);
        }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path_utf8);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(b, 1, at, f) == at;
    if (f) ok = fclose(f) == 0 && ok;
    ok = ok && tl_replace_file(tmp, path_utf8);
    if (!ok) tl_remove_file(tmp);
    free(b);
    return ok;
}

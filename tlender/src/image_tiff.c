// TIFF in (image_read.h): baseline and the extensions Blender's and other programs' files use. Classic and BigTIFF,
// either byte order; strips and tiles, chunky and planar; none, LZW, Deflate (8 and 32946), PackBits and JPEG; the
// horizontal and floating point predictors; 1 to 32-bit unsigned integer samples, signed 8 / 16, 16 / 32 / 64-bit floats;
// gray (either polarity), RGB, palette and CMYK, with alpha (associated or not). The first full resolution image.
#include "image_read.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"

typedef struct Tiff {
    const uint8_t* d;
    size_t n;
    bool be, big;
} Tiff;

static uint16_t t16(const Tiff* t, size_t at) {
    if (at + 2 > t->n) return 0;
    const uint8_t* p = t->d + at;
    return t->be ? (uint16_t)(p[0] << 8 | p[1]) : (uint16_t)(p[0] | p[1] << 8);
}
static uint32_t t32(const Tiff* t, size_t at) {
    if (at + 4 > t->n) return 0;
    const uint8_t* p = t->d + at;
    return t->be ? (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]
                 : (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}
static uint64_t t64(const Tiff* t, size_t at) {
    uint64_t a = t32(t, at), b = t32(t, at + 4);
    return t->be ? a << 32 | b : b << 32 | a;
}

typedef struct TiffTag {
    uint16_t tag, type;
    uint64_t count;
    size_t value_at; // where the values are (inline or at the offset)
} TiffTag;

static int type_size(int type) {
    switch (type) {
    case 1: case 2: case 6: case 7: return 1;
    case 3: case 8: return 2;
    case 4: case 9: case 11: case 13: return 4;
    case 5: case 10: case 12: case 16: case 17: case 18: return 8;
    default: return 0;
    }
}

static uint64_t tag_value(const Tiff* t, const TiffTag* g, uint64_t i) {
    int sz = type_size(g->type);
    size_t at = g->value_at + (size_t)i * sz;
    switch (g->type) {
    case 1: case 6: case 7: return at < t->n ? t->d[at] : 0;
    case 3: case 8: return t16(t, at);
    case 4: case 9: case 13: return t32(t, at);
    case 16: case 17: case 18: return t64(t, at);
    default: return 0;
    }
}

// --- LZW (TIFF's: MSB first, codes of 9 to 12 bits, the early change) ---

static size_t lzw_decode(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    struct LzwEntry { uint16_t prefix; uint8_t first, ch; uint16_t len; };
    struct LzwEntry* tab = malloc(sizeof *tab * 4096);
    if (!tab) return 0;
    for (int i = 0; i < 256; i++) tab[i].prefix = 0xffff, tab[i].first = tab[i].ch = (uint8_t)i, tab[i].len = 1;
    size_t o = 0, bitpos = 0, nbits = (size_t)n * 8;
    int width = 9, next = 258, old = -1;
    uint8_t stack[4096];
    while (bitpos + (size_t)width <= nbits) {
        int code = 0;
        for (int k = 0; k < width; k++, bitpos++) code = code << 1 | ((in[bitpos >> 3] >> (7 - (bitpos & 7))) & 1);
        if (code == 257) break;
        if (code == 256) {
            width = 9, next = 258, old = -1;
            continue;
        }
        int c = code;
        uint8_t first;
        if (c < next) {
            first = tab[c].first;
        } else if (c == next && old >= 0) {
            first = tab[old].first;
        } else {
            break; // damaged
        }
        if (old >= 0 && next < 4096) {
            tab[next].prefix = (uint16_t)old;
            tab[next].first = tab[old].first;
            tab[next].ch = first;
            tab[next].len = (uint16_t)(tab[old].len + 1);
            next++;
        }
        // emit code c
        int len = tab[c].len, k = len;
        for (int cc = c; cc != 0xffff && k > 0; cc = tab[cc].prefix) stack[--k] = tab[cc].ch;
        for (int i = 0; i < len && o < cap; i++) out[o++] = stack[i];
        old = c;
        if (next + 1 >= (1 << width) && width < 12) width++; // the early change
        if (o >= cap) break;
    }
    free(tab);
    return o;
}

// --- JPEG strips / tiles: the tables of JPEGTables put in front of an abbreviated stream ---

static uint8_t* jpeg_strip(const uint8_t* tables, size_t tl, const uint8_t* s, size_t sl, int* w, int* h) {
    uint8_t* buf = malloc(tl + sl + 4);
    if (!buf) return NULL;
    size_t at = 0;
    if (tables && tl > 4) { // tables without their EOI, the strip without its SOI
        memcpy(buf, tables, tl - 2);
        at = tl - 2;
        memcpy(buf + at, s + 2, sl - 2);
        at += sl - 2;
    } else {
        memcpy(buf, s, sl);
        at = sl;
    }
    char err[64];
    uint8_t* px = jpeg_decode_rgba(buf, at, w, h, err, sizeof err);
    free(buf);
    return px;
}

bool image_decode_tiff(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    Tiff t = { d, n, d[0] == 'M', false };
    if (n < 16) goto bad;
    t.big = t16(&t, 2) == 43;
    uint64_t ifd = t.big ? t64(&t, 8) : t32(&t, 4);
    TiffTag tags[64];
    int ntags = 0;
    for (int guard = 0; ifd && ifd < n && guard < 32; guard++) { // the first image that is not a reduced one
        ntags = 0;
        uint64_t cnt = t.big ? t64(&t, (size_t)ifd) : t16(&t, (size_t)ifd);
        size_t at = (size_t)ifd + (t.big ? 8 : 2), esz = t.big ? 20 : 12;
        bool reduced = false;
        for (uint64_t i = 0; i < cnt && ntags < 64; i++, at += esz) {
            if (at + esz > n) goto bad;
            TiffTag g;
            g.tag = t16(&t, at);
            g.type = t16(&t, at + 2);
            g.count = t.big ? t64(&t, at + 4) : t32(&t, at + 4);
            uint64_t bytes = g.count * (uint64_t)type_size(g.type);
            size_t vat = at + (t.big ? 12 : 8);
            g.value_at = bytes <= (t.big ? 8u : 4u) ? vat : (size_t)(t.big ? t64(&t, vat) : t32(&t, vat));
            if (g.tag == 254 && (tag_value(&t, &g, 0) & 1)) reduced = true;
            tags[ntags++] = g;
        }
        if (!reduced) break;
        ifd = t.big ? t64(&t, at) : t32(&t, at);
    }
    TiffTag* found[512] = { 0 };
    for (int i = 0; i < ntags; i++)
        if (tags[i].tag < 512) found[tags[i].tag] = &tags[i];
#define V(id, def) (found[id] ? tag_value(&t, found[id], 0) : (uint64_t)(def))
    int w = (int)V(256, 0), h = (int)V(257, 0), spp = (int)V(277, 1), comp = (int)V(259, 1), photo = (int)V(262, 1);
    int planar = (int)V(284, 1), pred = (int)V(317, 1);
    int bits = found[258] ? (int)tag_value(&t, found[258], 0) : 1;
    int fmt = found[339] ? (int)tag_value(&t, found[339], 0) : 1;
    int extra = found[338] && found[338]->count ? (int)tag_value(&t, found[338], 0) : -1;
    bool tiled = found[322] && found[324];
    int tw = tiled ? (int)V(322, 0) : w, th = tiled ? (int)V(323, 0) : (int)V(278, h);
    if (th <= 0 || th > h) th = h;
    const TiffTag* offs = tiled ? found[324] : found[273];
    const TiffTag* lens = tiled ? found[325] : found[279];
    if (!offs || w <= 0 || h <= 0 || spp < 1 || spp > 16 || tw <= 0) goto bad;
    if (comp != 1 && comp != 5 && comp != 8 && comp != 32946 && comp != 32773 && comp != 7) {
        imgr_err(err, cap, N_("Compressão de TIFF não suportada."));
        return false;
    }
    if (!(bits == 1 || bits == 2 || bits == 4 || bits == 8 || bits == 16 || bits == 32 || bits == 64) ||
        (fmt == 3 && bits < 16)) {
        imgr_err(err, cap, N_("Tipo de amostra de TIFF não suportado."));
        return false;
    }
    bool is_float = fmt == 3;
    int color = photo == 2 || photo == 6 ? 3 : photo == 5 ? 4 : 1; // RGB / YCbCr, CMYK, else gray / palette
    if (comp == 7) color = spp >= 3 ? 3 : 1, is_float = false, bits = 8; // JPEG gives RGB(A) 8-bit
    bool alpha = spp > color && (extra != 0 || spp == color + 1);
    bool assoc = extra == 1;
    bool fl_out = is_float;
    if (fl_out ? !imgr_allocf(out, w, h, err, cap) : !imgr_alloc8(out, w, h, err, cap)) return false;
    const TiffTag* cmap = found[320];
    const TiffTag* jtab = found[347];
    int nplanes = planar == 2 ? spp : 1;
    int sps = planar == 2 ? 1 : spp; // samples per pixel in a chunk
    int across = (w + tw - 1) / tw, down = (h + th - 1) / th;
    int per_plane = tiled ? across * down : down;
    size_t row_bytes = ((size_t)tw * sps * bits + 7) / 8, chunk_bytes = row_bytes * th;
    uint8_t* buf = malloc(chunk_bytes + 16);
    if (!buf) goto bad_free;
    for (int plane = 0; plane < nplanes; plane++)
        for (int ci = 0; ci < per_plane; ci++) {
            int idx = plane * per_plane + ci;
            if ((uint64_t)idx >= offs->count) goto bad_buf;
            size_t so = (size_t)tag_value(&t, offs, (uint64_t)idx);
            size_t sl = lens && (uint64_t)idx < lens->count ? (size_t)tag_value(&t, lens, (uint64_t)idx) : n - so;
            if (so >= n || sl > n - so) goto bad_buf;
            int x0 = tiled ? (ci % across) * tw : 0, y0 = tiled ? (ci / across) * th : ci * th;
            int rows = th, cols = tw;
            if (!tiled && y0 + rows > h) rows = h - y0;
            size_t want = row_bytes * rows;
            const uint8_t* src = d + so;
            uint8_t* jpx = NULL;
            if (comp == 7) {
                int jw = 0, jh = 0;
                jpx = jpeg_strip(jtab ? d + jtab->value_at : NULL, jtab ? (size_t)jtab->count : 0, src, sl, &jw, &jh);
                if (!jpx) goto bad_buf;
                for (int y = 0; y < rows && y < jh; y++)
                    for (int x = 0; x < cols && x < jw; x++) {
                        int ox = x0 + x, oy = y0 + y;
                        if (ox >= w || oy >= h) continue;
                        uint8_t* o = out->rgba8 + ((size_t)oy * w + ox) * 4;
                        const uint8_t* s = jpx + ((size_t)y * jw + x) * 4;
                        if (color == 1) o[0] = o[1] = o[2] = s[0];
                        else memcpy(o, s, 3);
                        o[3] = 255;
                    }
                free(jpx);
                continue;
            }
            memset(buf, 0, chunk_bytes);
            if (comp == 1) {
                memcpy(buf, src, sl < want ? sl : want);
            } else if (comp == 5) {
                lzw_decode(src, sl, buf, want);
            } else if (comp == 8 || comp == 32946) {
                if (!imgr_inflate(src, sl, buf, want)) goto bad_buf;
            } else if (comp == 32773) {
                if (!imgr_packbits(src, sl, buf, want)) goto bad_buf;
            }
            int bps = bits / 8;
            if (pred == 2 && bits >= 8) { // horizontal differencing per sample
                for (int y = 0; y < rows; y++) {
                    uint8_t* r = buf + row_bytes * y;
                    for (int x = 1; x < cols; x++)
                        for (int s = 0; s < sps; s++) {
                            size_t a = ((size_t)x * sps + s) * bps, b = ((size_t)(x - 1) * sps + s) * bps;
                            if (bits == 8) r[a] = (uint8_t)(r[a] + r[b]);
                            else if (bits == 16) {
                                uint16_t va = t.be ? (uint16_t)(r[a] << 8 | r[a + 1]) : (uint16_t)(r[a] | r[a + 1] << 8);
                                uint16_t vb = t.be ? (uint16_t)(r[b] << 8 | r[b + 1]) : (uint16_t)(r[b] | r[b + 1] << 8);
                                uint16_t v = (uint16_t)(va + vb);
                                if (t.be) r[a] = (uint8_t)(v >> 8), r[a + 1] = (uint8_t)v;
                                else r[a] = (uint8_t)v, r[a + 1] = (uint8_t)(v >> 8);
                            } else if (bits == 32) {
                                Tiff q = { r, row_bytes, t.be, false };
                                uint32_t v = t32(&q, a) + t32(&q, b);
                                for (int k = 0; k < 4; k++) r[a + k] = (uint8_t)(t.be ? v >> (24 - 8 * k) : v >> (8 * k));
                            }
                        }
                }
            } else if (pred == 3 && is_float) { // floating point: bytes delta coded, then split into planes MSB first
                uint8_t* tmp = malloc(row_bytes + 1);
                if (!tmp) goto bad_buf;
                size_t count = (size_t)cols * sps;
                for (int y = 0; y < rows; y++) {
                    uint8_t* r = buf + row_bytes * y;
                    for (size_t i = (size_t)sps; i < count * bps; i++) r[i] = (uint8_t)(r[i] + r[i - sps]); // libtiff: stride = samples
                    memcpy(tmp, r, count * bps);
                    for (size_t i = 0; i < count; i++)
                        for (int b = 0; b < bps; b++) {
                            uint8_t v = tmp[(size_t)b * count + i]; // plane b holds byte b from the top
                            r[i * bps + (t.be ? b : bps - 1 - b)] = v;
                        }
                }
                free(tmp);
            }
            Tiff q = { buf, chunk_bytes, t.be, false };
            // the common case, 8-bit RGB(A) interleaved: the bytes as they are
            bool fast8 = bits == 8 && fmt != 2 && photo == 2 && planar != 2 && sps >= 3 && !fl_out;
            if (fast8)
                for (int y = 0; y < rows && y0 + y < h; y++) {
                    const uint8_t* r = buf + row_bytes * y;
                    uint8_t* o = out->rgba8 + ((size_t)(y0 + y) * w + x0) * 4;
                    int n = cols < w - x0 ? cols : w - x0;
                    bool a = alpha && sps > 3;
                    for (int x = 0; x < n; x++, r += sps, o += 4)
                        o[0] = r[0], o[1] = r[1], o[2] = r[2], o[3] = a ? r[3] : 255;
                }
            if (!fast8)
            for (int y = 0; y < rows; y++) {
                int oy = y0 + y;
                if (oy >= h) break;
                const uint8_t* r = buf + row_bytes * y;
                for (int x = 0; x < cols; x++) {
                    int ox = x0 + x;
                    if (ox >= w) break;
                    float v[16];
                    for (int s = 0; s < sps; s++) {
                        size_t si = (size_t)x * sps + s;
                        float f;
                        if (bits < 8) {
                            size_t bit = si * bits;
                            unsigned u = (r[bit >> 3] >> (8 - bits - (bit & 7))) & ((1u << bits) - 1);
                            f = photo == 3 ? (float)u : u / (float)((1u << bits) - 1);
                        } else if (bits == 8) {
                            f = fmt == 2 ? ((int8_t)r[si] + 128) / 255.0f : photo == 3 ? (float)r[si] : r[si] / 255.0f;
                        } else if (bits == 16) {
                            uint16_t u = t16(&q, (size_t)(r - buf) + si * 2);
                            if (is_float) f = imgr_half(u);
                            else if (fmt == 2) f = ((int16_t)u + 32768) / 65535.0f;
                            else f = photo == 3 ? (float)u : u / 65535.0f;
                        } else if (bits == 32) {
                            uint32_t u = t32(&q, (size_t)(r - buf) + si * 4);
                            if (is_float) memcpy(&f, &u, sizeof f);
                            else f = (float)((double)u / 4294967295.0);
                        } else {
                            uint64_t u = t64(&q, (size_t)(r - buf) + si * 8);
                            double dd;
                            memcpy(&dd, &u, sizeof dd);
                            f = is_float ? (float)dd : (float)((double)u / 18446744073709551615.0);
                        }
                        v[s] = f;
                    }
                    size_t oi = (size_t)oy * w + ox;
                    if (planar == 2) { // one sample of the pixel: its channel
                        int c = plane;
                        float f = v[0];
                        int k = c < color ? (color == 1 ? -1 : c) : (alpha && c == color ? 3 : -2);
                        if (k == -2) continue;
                        if (fl_out) {
                            float* o = out->rgbaf + oi * 4;
                            if (k == -1) o[0] = o[1] = o[2] = f;
                            else o[k] = f;
                        } else {
                            uint8_t* o = out->rgba8 + oi * 4;
                            uint8_t b = (uint8_t)(fminf(fmaxf(f, 0.0f), 1.0f) * 255.0f + 0.5f);
                            if (k == -1) o[0] = o[1] = o[2] = b;
                            else o[k] = b;
                        }
                        continue;
                    }
                    float rgba[4] = { 0, 0, 0, 1 };
                    if (photo == 3 && cmap) { // palette: 16-bit entries, all reds then greens then blues
                        uint64_t ncol = cmap->count / 3, i = (uint64_t)v[0];
                        if (i >= ncol) i = 0;
                        for (int k = 0; k < 3; k++) rgba[k] = tag_value(&t, cmap, i + ncol * k) / 65535.0f;
                    } else if (color == 4) {
                        float k = 1.0f - v[3];
                        rgba[0] = (1.0f - v[0]) * k, rgba[1] = (1.0f - v[1]) * k, rgba[2] = (1.0f - v[2]) * k;
                    } else if (color == 3) {
                        rgba[0] = v[0], rgba[1] = sps > 1 ? v[1] : v[0], rgba[2] = sps > 2 ? v[2] : v[0];
                    } else {
                        float g = photo == 0 ? 1.0f - v[0] : v[0];
                        rgba[0] = rgba[1] = rgba[2] = g;
                    }
                    if (alpha && sps > color) rgba[3] = v[color];
                    if (fl_out) {
                        memcpy(out->rgbaf + oi * 4, rgba, sizeof rgba);
                    } else {
                        uint8_t* o = out->rgba8 + oi * 4;
                        for (int k = 0; k < 4; k++) o[k] = (uint8_t)(fminf(fmaxf(rgba[k], 0.0f), 1.0f) * 255.0f + 0.5f);
                    }
                }
            }
        }
    free(buf);
    // planar images: the inversion of WhiteIsZero, the alpha of images without one
    size_t np = (size_t)w * h;
    if (planar == 2) {
        for (size_t i = 0; i < np; i++) {
            if (fl_out) {
                float* o = out->rgbaf + i * 4;
                if (photo == 0) o[0] = o[1] = o[2] = 1.0f - o[0];
                if (!alpha) o[3] = 1.0f;
            } else {
                uint8_t* o = out->rgba8 + i * 4;
                if (photo == 0) o[0] = o[1] = o[2] = (uint8_t)(255 - o[0]);
                if (!alpha) o[3] = 255;
            }
        }
    }
    if (assoc && alpha && !fl_out) { // associated alpha: straight 8-bit color (float images stay premultiplied, as Blender's)
        for (size_t i = 0; i < np; i++) {
            uint8_t* o = out->rgba8 + i * 4;
            if (o[3] > 0 && o[3] < 255)
                for (int k = 0; k < 3; k++) {
                    unsigned c = (o[k] * 255u + o[3] / 2) / o[3];
                    o[k] = (uint8_t)(c > 255 ? 255 : c);
                }
        }
    }
    return true;
bad_buf:
    free(buf);
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo TIFF danificado."));
    return false;
}

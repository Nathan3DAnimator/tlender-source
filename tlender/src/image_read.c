// Image files in (image_read.h): the format by the first bytes, and the small formats' readers: Targa, BMP, Iris / SGI,
// Photoshop (the merged image), DPX and Cineon. The bigger ones have files of their own: image_tiff.c, image_dds.c,
// image_webp.c, image_jp2.c, image_exr.c, image_wic.c (and PNG / JPEG in image.c / image_jpeg.c, Radiance in
// image_hdr.c).
#include "image_read.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "image.h"
#include "image_hdr.h"
#include "io_fbx_internal.h"
#include "platform.h"

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

void imgr_err(char* err, size_t cap, const char* msgid) {
    if (err && cap) snprintf(err, cap, "%s", TR(msgid));
}

void image_decoded_free(ImageDecoded* d) {
    free(d->rgba8);
    free(d->rgbaf);
    free(d->rgba16);
    d->rgba8 = NULL;
    d->rgbaf = NULL;
    d->rgba16 = NULL;
    d->w = d->h = 0;
}

static bool size_ok(int w, int h) { return w > 0 && h > 0 && w <= 65536 && h <= 65536 && (int64_t)w * h <= ((int64_t)1 << 30); }

bool imgr_alloc8(ImageDecoded* out, int w, int h, char* err, size_t cap) {
    if (!size_ok(w, h)) {
        imgr_err(err, cap, N_("Tamanho de imagem inválido."));
        return false;
    }
    out->rgba8 = calloc((size_t)w * h, 4);
    if (!out->rgba8) {
        imgr_err(err, cap, N_("Memória insuficiente para a imagem."));
        return false;
    }
    out->w = w;
    out->h = h;
    return true;
}

bool imgr_allocf(ImageDecoded* out, int w, int h, char* err, size_t cap) {
    if (!size_ok(w, h)) {
        imgr_err(err, cap, N_("Tamanho de imagem inválido."));
        return false;
    }
    out->rgbaf = calloc((size_t)w * h * 4, sizeof(float));
    if (!out->rgbaf) {
        imgr_err(err, cap, N_("Memória insuficiente para a imagem."));
        return false;
    }
    out->w = w;
    out->h = h;
    return true;
}

float imgr_half(uint16_t h) {
    uint32_t s = (uint32_t)(h >> 15) << 31, e = (h >> 10) & 0x1f, m = h & 0x3ff, u;
    if (e == 0) {
        if (m == 0) u = s;
        else { // subnormal
            e = 127 - 15 + 1;
            while (!(m & 0x400)) m <<= 1, e--;
            u = s | e << 23 | (m & 0x3ff) << 13;
        }
    } else if (e == 31) {
        u = s | 0x7f800000u | m << 13;
    } else {
        u = s | (e + 112) << 23 | m << 13;
    }
    float f;
    memcpy(&f, &u, sizeof f);
    return f;
}

size_t imgr_packbits(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    size_t i = 0, o = 0;
    while (o < cap) {
        if (i >= n) return 0;
        int c = (int8_t)in[i++];
        if (c >= 0) {
            size_t k = (size_t)c + 1;
            if (i + k > n || o + k > cap) return 0;
            memcpy(out + o, in + i, k);
            i += k, o += k;
        } else if (c != -128) {
            size_t k = (size_t)(1 - c);
            if (i >= n || o + k > cap) return 0;
            memset(out + o, in[i++], k);
            o += k;
        }
    }
    return i;
}

bool imgr_inflate(const uint8_t* in, size_t n, uint8_t* out, size_t cap) { return fbx_inflate(in, n, out, cap); }

static uint16_t le16(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t le32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t be16(const uint8_t* p) { return (uint16_t)(p[0] << 8 | p[1]); }
static uint32_t be32(const uint8_t* p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }

static float srgb_encode(float c) {
    if (!(c > 0.0f)) return 0.0f;
    if (c >= 1.0f) return 1.0f;
    return c < 0.0031308f ? c * 12.92f : 1.055f * powf(c, 1.0f / 2.4f) - 0.055f;
}

uint8_t* image_decoded_to_rgba8(const ImageDecoded* d) {
    size_t n = (size_t)d->w * d->h;
    uint8_t* o = malloc(n * 4 + 1);
    if (!o) return NULL;
    if (d->rgba8) {
        memcpy(o, d->rgba8, n * 4);
        return o;
    }
    for (size_t i = 0; i < n; i++) {
        const float* c = d->rgbaf + i * 4;
        for (int k = 0; k < 3; k++) o[i * 4 + k] = (uint8_t)(srgb_encode(c[k]) * 255.0f + 0.5f);
        float a = c[3] < 0.0f ? 0.0f : c[3] > 1.0f ? 1.0f : c[3];
        o[i * 4 + 3] = (uint8_t)(a * 255.0f + 0.5f);
    }
    return o;
}

// ---------------------------------------------------------------------------
// Dispatch
// ---------------------------------------------------------------------------

static const char* ext_of(const char* name) {
    if (!name) return "";
    const char* dot = strrchr(name, '.');
    const char* sl = strrchr(name, '/');
    const char* bs = strrchr(name, '\\');
    if (!dot || (sl && dot < sl) || (bs && dot < bs)) return "";
    return dot + 1;
}

static bool ext_is(const char* name, const char* list) { // list: "tga;tpic"
    const char* e = ext_of(name);
    size_t el = strlen(e);
    if (!el) return false;
    for (const char* p = list; *p;) {
        const char* q = strchr(p, ';');
        size_t l = q ? (size_t)(q - p) : strlen(p);
        if (l == el) {
            bool same = true;
            for (size_t i = 0; i < l && same; i++) same = tolower((unsigned char)e[i]) == p[i];
            if (same) return true;
        }
        if (!q) break;
        p = q + 1;
    }
    return false;
}

#define EXT_LIST "png;jpg;jpeg;jpe;jfif;tga;tpic;bmp;dib;tif;tiff;tx;psd;psb;pdd;sgi;rgb;rgba;bw;int;inta;dds;dpx;cin;webp;jp2;j2k;j2c;jpf;jpx;exr;sxr;mxr;hdr;rgbe;avif;heic;heif;gif;ico;jxr;wdp"

bool image_extension_supported(const char* path) { return ext_is(path, EXT_LIST); }

const char* image_extensions_filter(void) { return EXT_LIST; }

const char* image_video_extensions_filter(void) {
    return EXT_LIST ";mp4;mov;avi;mkv;webm;m4v;wmv;mpg;mpeg;mts;m2ts;ogv";
}

const char* image_format_of(const uint8_t* d, size_t n, const char* name) {
    if (n >= 8 && memcmp(d, "\x89PNG\r\n\x1a\n", 8) == 0) return "PNG";
    if (n >= 3 && d[0] == 0xFF && d[1] == 0xD8 && d[2] == 0xFF) return "JPEG";
    if (n >= 4 && d[0] == 0x76 && d[1] == 0x2f && d[2] == 0x31 && d[3] == 0x01) return "OpenEXR";
    if (n >= 2 && d[0] == '#' && d[1] == '?') return "HDR";
    if (n >= 4 && ((d[0] == 'I' && d[1] == 'I' && (d[2] == 42 || d[2] == 43) && d[3] == 0) ||
                   (d[0] == 'M' && d[1] == 'M' && d[2] == 0 && (d[3] == 42 || d[3] == 43))))
        return "TIFF";
    if (n >= 2 && d[0] == 'B' && d[1] == 'M') return "BMP";
    if (n >= 4 && memcmp(d, "8BPS", 4) == 0) return "PSD";
    if (n >= 4 && memcmp(d, "DDS ", 4) == 0) return "DDS";
    if (n >= 4 && (memcmp(d, "SDPX", 4) == 0 || memcmp(d, "XPDS", 4) == 0)) return "DPX";
    if (n >= 4 && be32(d) == 0x802A5FD7u) return "Cineon";
    if (n >= 12 && memcmp(d, "RIFF", 4) == 0 && memcmp(d + 8, "WEBP", 4) == 0) return "WebP";
    if (n >= 12 && memcmp(d, "\x00\x00\x00\x0cjP  \r\n\x87\n", 12) == 0) return "JPEG 2000";
    if (n >= 4 && d[0] == 0xFF && d[1] == 0x4F && d[2] == 0xFF && d[3] == 0x51) return "JPEG 2000";
    if (n >= 2 && be16(d) == 474) return "Iris";
    if (n >= 12 && memcmp(d + 4, "ftyp", 4) == 0) return "HEIF"; // AVIF / HEIC (ISO base media)
    if (n >= 6 && (memcmp(d, "GIF87a", 6) == 0 || memcmp(d, "GIF89a", 6) == 0)) return "GIF";
    if (n >= 18 && ext_is(name, "tga;tpic")) return "TGA";
    if (n >= 6 && ext_is(name, "ico;cur") && le16(d) == 0 && (le16(d + 2) == 1 || le16(d + 2) == 2)) return "ICO";
    if (n >= 4 && d[0] == 'I' && d[1] == 'I' && d[2] == 0xBC) return "JPEG XR";
    if (n >= 18 && (d[2] == 1 || d[2] == 2 || d[2] == 3 || d[2] == 9 || d[2] == 10 || d[2] == 11) && d[1] <= 1 &&
        (d[16] == 8 || d[16] == 15 || d[16] == 16 || d[16] == 24 || d[16] == 32))
        return "TGA"; // Targa has no signature: a plausible header
    return "";
}

static bool decode_png_jpeg(const uint8_t* d, size_t n, bool jpeg, ImageDecoded* out, char* err, size_t cap) {
    int w = 0, h = 0;
    uint8_t* px = jpeg ? jpeg_decode_rgba(d, n, &w, &h, err, cap) : png_decode_rgba16(d, n, &w, &h, &out->rgba16, err, cap);
    if (!px) return false;
    out->rgba8 = px;
    out->w = w;
    out->h = h;
    return true;
}

static bool decode_hdr(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    int w = 0, h = 0;
    float* f = hdr_decode_rgba(d, n, &w, &h, err, cap);
    if (!f) return false;
    out->rgbaf = f;
    out->w = w;
    out->h = h;
    return true;
}

bool image_decode_bytes(const uint8_t* d, size_t n, const char* name, ImageDecoded* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    if (err && cap) err[0] = '\0';
    const char* f = image_format_of(d, n, name);
    snprintf(out->format, sizeof out->format, "%s", f);
    bool ok;
    if (!strcmp(f, "PNG")) ok = decode_png_jpeg(d, n, false, out, err, cap);
    else if (!strcmp(f, "JPEG")) ok = decode_png_jpeg(d, n, true, out, err, cap);
    else if (!strcmp(f, "OpenEXR")) ok = image_decode_exr(d, n, out, err, cap);
    else if (!strcmp(f, "HDR")) ok = decode_hdr(d, n, out, err, cap);
    else if (!strcmp(f, "TIFF")) ok = image_decode_tiff(d, n, out, err, cap);
    else if (!strcmp(f, "BMP")) ok = image_decode_bmp(d, n, out, err, cap);
    else if (!strcmp(f, "PSD")) ok = image_decode_psd(d, n, out, err, cap);
    else if (!strcmp(f, "DDS")) ok = image_decode_dds(d, n, out, err, cap);
    else if (!strcmp(f, "DPX")) ok = image_decode_dpx(d, n, out, err, cap);
    else if (!strcmp(f, "Cineon")) ok = image_decode_cineon(d, n, out, err, cap);
    else if (!strcmp(f, "WebP")) ok = image_decode_webp(d, n, out, err, cap);
    else if (!strcmp(f, "JPEG 2000")) ok = image_decode_jp2(d, n, out, err, cap);
    else if (!strcmp(f, "Iris")) ok = image_decode_sgi(d, n, out, err, cap);
    else if (!strcmp(f, "TGA")) ok = image_decode_tga(d, n, out, err, cap);
    else ok = image_decode_wic(d, n, out, err, cap); // HEIF / AVIF, GIF, ICO, JPEG XR and whatever Windows knows
    if (ok && !f[0]) snprintf(out->format, sizeof out->format, "WIC");
    if (!ok) {
        image_decoded_free(out);
        if (err && cap && !err[0]) imgr_err(err, cap, N_("Formato de imagem não reconhecido."));
    }
    return ok;
}

bool image_read_file(const char* path, ImageDecoded* out, char* err, size_t cap) {
    memset(out, 0, sizeof *out);
    FILE* f = path && path[0] ? tl_fopen(path, "rb") : NULL;
    if (!f) {
        imgr_err(err, cap, N_("Não foi possível abrir o arquivo."));
        return false;
    }
    size_t bcap = 1 << 16, len = 0;
    uint8_t* buf = malloc(bcap);
    while (buf) {
        if (len == bcap) {
            uint8_t* q = realloc(buf, bcap * 2);
            if (!q) {
                free(buf);
                buf = NULL;
                break;
            }
            buf = q;
            bcap *= 2;
        }
        size_t k = fread(buf + len, 1, bcap - len, f);
        len += k;
        if (k == 0) break;
    }
    fclose(f);
    if (!buf) {
        imgr_err(err, cap, N_("Memória insuficiente para a imagem."));
        return false;
    }
    bool ok = image_decode_bytes(buf, len, path, out, err, cap);
    free(buf);
    return ok;
}

// ---------------------------------------------------------------------------
// Targa
// ---------------------------------------------------------------------------

static void tga_px(const uint8_t* p, int bpp, const uint8_t* pal, int pal_bits, int pal_n, int pal_first, bool gray,
                   uint8_t o[4]) {
    if (pal) {
        int i = bpp == 16 ? le16(p) : p[0];
        i -= pal_first;
        if (i < 0 || i >= pal_n) i = 0;
        tga_px(pal + (size_t)i * ((pal_bits + 7) / 8), pal_bits == 15 ? 16 : pal_bits, NULL, 0, 0, 0, false, o);
        return;
    }
    if (gray) {
        o[0] = o[1] = o[2] = p[0];
        o[3] = bpp == 16 ? p[1] : 255;
        return;
    }
    if (bpp == 15 || bpp == 16) {
        uint16_t v = le16(p);
        o[2] = (uint8_t)(((v & 31) * 255 + 15) / 31);
        o[1] = (uint8_t)((((v >> 5) & 31) * 255 + 15) / 31);
        o[0] = (uint8_t)((((v >> 10) & 31) * 255 + 15) / 31);
        o[3] = (v & 0x8000) ? 255 : 0;
        return;
    }
    o[0] = p[2], o[1] = p[1], o[2] = p[0];
    o[3] = bpp == 32 ? p[3] : 255;
}

bool image_decode_tga(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 18) goto bad;
    int idlen = d[0], cmtype = d[1], type = d[2];
    int pal_first = le16(d + 3), pal_n = le16(d + 5), pal_bits = d[7];
    int w = le16(d + 12), h = le16(d + 14), bpp = d[16], desc = d[17];
    bool rle = type >= 9, gray = (type & 7) == 3, mapped = (type & 7) == 1;
    if (!((type & 7) >= 1 && (type & 7) <= 3) || (mapped && !cmtype)) goto bad;
    int bytes = (bpp + 7) / 8;
    if (bytes < 1 || bytes > 4) goto bad;
    size_t p = 18 + (size_t)idlen;
    const uint8_t* pal = NULL;
    if (cmtype) {
        size_t pl = (size_t)pal_n * ((pal_bits + 7) / 8);
        if (p + pl > n) goto bad;
        pal = d + p;
        p += pl;
    }
    if (!mapped) pal = NULL;
    if (!imgr_alloc8(out, w, h, err, cap)) return false;
    size_t total = (size_t)w * h;
    bool alpha_bits = (desc & 15) > 0 || (pal && pal_bits == 32);
    bool any_alpha = false;
    uint8_t px[4];
    for (size_t i = 0; i < total;) {
        int run = 1;
        bool repeat = false;
        if (rle) {
            if (p >= n) goto bad_free;
            run = (d[p] & 127) + 1;
            repeat = (d[p] & 128) != 0;
            p++;
        }
        for (int k = 0; k < run && i < total; k++, i++) {
            if (!repeat || k == 0) {
                if (p + (size_t)bytes > n) goto bad_free;
                tga_px(d + p, bpp, pal, pal_bits, pal_n, pal_first, gray, px);
                p += (size_t)bytes;
            }
            int x = (int)(i % (size_t)w), y = (int)(i / (size_t)w);
            if (desc & 0x10) x = w - 1 - x;
            if (!(desc & 0x20)) y = h - 1 - y; // bottom-up unless the top-left origin bit
            memcpy(out->rgba8 + ((size_t)y * w + x) * 4, px, 4);
            if (px[3]) any_alpha = true;
        }
    }
    // no alpha declared, or an alpha channel all zero (writers that leave it out): opaque
    bool has_alpha_ch = (bpp == 32 || bpp == 16 || (pal && (pal_bits == 32 || pal_bits == 16))) && !(gray && bpp == 8);
    if (has_alpha_ch && (!alpha_bits || !any_alpha) && !(gray && bpp == 16))
        for (size_t i = 0; i < total; i++) out->rgba8[i * 4 + 3] = 255;
    return true;
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo Targa danificado."));
    return false;
}

// ---------------------------------------------------------------------------
// BMP
// ---------------------------------------------------------------------------

static int mask_shift(uint32_t m) {
    int s = 0;
    if (!m) return 0;
    while (!(m & 1)) m >>= 1, s++;
    return s;
}

static uint8_t mask_value(uint32_t v, uint32_t m) {
    if (!m) return 0;
    int s = mask_shift(m);
    uint32_t mm = m >> s, x = (v & m) >> s;
    return (uint8_t)((x * 255 + mm / 2) / mm);
}

bool image_decode_bmp(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 26) goto bad;
    uint32_t off = le32(d + 10), hs = le32(d + 14);
    int32_t w, h;
    int bpp, comp = 0, colors = 0;
    if (hs == 12) {
        w = le16(d + 18);
        h = (int16_t)le16(d + 20);
        bpp = le16(d + 24);
    } else {
        if (hs < 40 || 14 + (size_t)hs > n) goto bad;
        w = (int32_t)le32(d + 18);
        h = (int32_t)le32(d + 22);
        bpp = le16(d + 28);
        comp = (int)le32(d + 30);
        colors = (int)le32(d + 46);
    }
    bool top_down = h < 0;
    if (h < 0) h = -h;
    if (comp == 4 || comp == 5) { // an embedded JPEG / PNG
        if (off >= n) goto bad;
        return decode_png_jpeg(d + off, n - off, comp == 4, out, err, cap);
    }
    uint32_t mr = 0, mg = 0, mb = 0, ma = 0;
    size_t pal_at = 14 + hs;
    if (comp == 3 || comp == 6) {
        if (hs >= 52) {
            mr = le32(d + 54), mg = le32(d + 58), mb = le32(d + 62);
            if (hs >= 56) ma = le32(d + 66);
        } else {
            if (pal_at + 12 > n) goto bad;
            mr = le32(d + pal_at), mg = le32(d + pal_at + 4), mb = le32(d + pal_at + 8);
            pal_at += 12;
            if (comp == 6) {
                if (pal_at + 4 > n) goto bad;
                ma = le32(d + pal_at);
                pal_at += 4;
            }
        }
    } else if (bpp == 16) {
        mr = 0x7C00, mg = 0x03E0, mb = 0x001F;
    } else if (bpp == 32) {
        mr = 0xFF0000, mg = 0xFF00, mb = 0xFF;
        if (hs >= 56) ma = le32(d + 66); // v4 / v5 may declare alpha even for BI_RGB
    }
    if (hs >= 108 && comp == 0 && bpp == 32 && ma == 0) ma = 0; // BI_RGB: the 4th byte is unused (checked below)
    int pal_size = hs == 12 ? 3 : 4;
    int pal_n = bpp <= 8 ? (colors ? colors : 1 << bpp) : 0;
    if (pal_n > 256) pal_n = 256;
    if (bpp <= 8 && pal_at + (size_t)pal_n * pal_size > n) goto bad;
    const uint8_t* pal = d + pal_at;
    if (!imgr_alloc8(out, w, h, err, cap)) return false;
    bool alpha32 = bpp == 32 && comp == 0; // BI_RGB 32 bits: alpha only if some byte is set
    bool any_alpha = false;
    if (comp == 1 || comp == 2) { // RLE8 / RLE4
        size_t p = off;
        int x = 0, y = 0;
        while (p + 1 < n && y < h) {
            int c = d[p], v = d[p + 1];
            p += 2;
            if (c > 0) {
                for (int k = 0; k < c && x < w; k++, x++) {
                    int idx = comp == 1 ? v : (k & 1 ? v & 15 : v >> 4);
                    if (idx >= pal_n) idx = 0;
                    int yy = top_down ? y : h - 1 - y;
                    uint8_t* o = out->rgba8 + ((size_t)yy * w + x) * 4;
                    o[0] = pal[idx * pal_size + 2], o[1] = pal[idx * pal_size + 1], o[2] = pal[idx * pal_size], o[3] = 255;
                }
            } else if (v == 0) {
                x = 0, y++;
            } else if (v == 1) {
                break;
            } else if (v == 2) {
                if (p + 1 >= n) break;
                x += d[p], y += d[p + 1];
                p += 2;
            } else {
                size_t bytes = comp == 1 ? (size_t)v : ((size_t)v + 1) / 2;
                if (p + bytes > n) goto bad_free;
                for (int k = 0; k < v && x < w; k++, x++) {
                    int idx = comp == 1 ? d[p + k] : (k & 1 ? d[p + k / 2] & 15 : d[p + k / 2] >> 4);
                    if (idx >= pal_n) idx = 0;
                    int yy = top_down ? y : h - 1 - y;
                    uint8_t* o = out->rgba8 + ((size_t)yy * w + x) * 4;
                    o[0] = pal[idx * pal_size + 2], o[1] = pal[idx * pal_size + 1], o[2] = pal[idx * pal_size], o[3] = 255;
                }
                p += bytes + (bytes & 1);
            }
        }
        return true;
    }
    size_t stride = (((size_t)w * bpp + 31) / 32) * 4;
    if (off + stride * (size_t)(h - 1) + ((size_t)w * bpp + 7) / 8 > n) goto bad_free;
    for (int y = 0; y < h; y++) {
        const uint8_t* row = d + off + stride * (size_t)y;
        int yy = top_down ? y : h - 1 - y;
        uint8_t* o = out->rgba8 + (size_t)yy * w * 4;
        for (int x = 0; x < w; x++, o += 4) {
            if (bpp <= 8) {
                int bit = x * bpp, idx = (row[bit >> 3] >> (8 - bpp - (bit & 7))) & ((1 << bpp) - 1);
                if (idx >= pal_n) idx = 0;
                o[0] = pal[idx * pal_size + 2], o[1] = pal[idx * pal_size + 1], o[2] = pal[idx * pal_size], o[3] = 255;
            } else if (bpp == 24) {
                o[0] = row[x * 3 + 2], o[1] = row[x * 3 + 1], o[2] = row[x * 3], o[3] = 255;
            } else {
                uint32_t v = bpp == 16 ? le16(row + x * 2) : le32(row + x * 4);
                o[0] = mask_value(v, mr), o[1] = mask_value(v, mg), o[2] = mask_value(v, mb);
                o[3] = alpha32 ? (uint8_t)(v >> 24) : ma ? mask_value(v, ma) : 255;
                if (alpha32 && o[3]) any_alpha = true;
            }
        }
    }
    if (alpha32 && !any_alpha)
        for (size_t i = 0; i < (size_t)w * h; i++) out->rgba8[i * 4 + 3] = 255;
    return true;
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo BMP danificado."));
    return false;
}

// ---------------------------------------------------------------------------
// Iris / SGI
// ---------------------------------------------------------------------------

// One RLE row of `w` samples (1 or 2 bytes each) into out (16-bit samples, big-endian in the file).
static bool sgi_unrle(const uint8_t* d, size_t n, size_t at, int bpc, int w, uint16_t* out) {
    int x = 0;
    for (;;) {
        if (at + (size_t)bpc > n) return false;
        int c = bpc == 1 ? d[at] : be16(d + at);
        at += (size_t)bpc;
        int cnt = c & 0x7f;
        if (!cnt) return x == w || x > 0; // the row's end
        if (c & 0x80) {
            if (at + (size_t)cnt * bpc > n) return false;
            for (int k = 0; k < cnt && x < w; k++, x++, at += (size_t)bpc) out[x] = bpc == 1 ? d[at] : be16(d + at);
        } else {
            if (at + (size_t)bpc > n) return false;
            uint16_t v = bpc == 1 ? d[at] : be16(d + at);
            at += (size_t)bpc;
            for (int k = 0; k < cnt && x < w; k++, x++) out[x] = v;
        }
    }
}

bool image_decode_sgi(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 512 || be16(d) != 474) goto bad;
    int storage = d[2], bpc = d[3], dim = be16(d + 4), w = be16(d + 6), h = dim >= 2 ? be16(d + 8) : 1;
    int z = dim >= 3 ? be16(d + 10) : 1;
    if ((bpc != 1 && bpc != 2) || z < 1) goto bad;
    if (!imgr_alloc8(out, w, h, err, cap)) return false;
    uint16_t* row = malloc(sizeof(uint16_t) * (size_t)w);
    if (!row) goto bad_free;
    int zc = z > 4 ? 4 : z;
    for (int c = 0; c < zc; c++)
        for (int y = 0; y < h; y++) {
            if (storage == 1) {
                size_t ti = (size_t)c * h + y;
                if (512 + (ti + 1) * 4 > n) goto bad_row;
                size_t start = be32(d + 512 + ti * 4);
                memset(row, 0, sizeof(uint16_t) * (size_t)w);
                if (!sgi_unrle(d, n, start, bpc, w, row)) goto bad_row;
            } else {
                size_t at = 512 + (((size_t)c * h + y) * w) * bpc;
                if (at + (size_t)w * bpc > n) goto bad_row;
                for (int x = 0; x < w; x++) row[x] = bpc == 1 ? d[at + x] : be16(d + at + (size_t)x * 2);
            }
            uint8_t* o = out->rgba8 + (size_t)(h - 1 - y) * w * 4; // bottom row first in the file
            for (int x = 0; x < w; x++) {
                uint8_t v = bpc == 1 ? (uint8_t)row[x] : (uint8_t)((row[x] * 255u + 32767u) / 65535u);
                if (zc <= 2 && c == 0) o[x * 4] = o[x * 4 + 1] = o[x * 4 + 2] = v;
                else if (zc == 2 && c == 1) o[x * 4 + 3] = v;
                else o[x * 4 + c] = v;
            }
        }
    if (zc == 1 || zc == 3)
        for (size_t i = 0; i < (size_t)w * h; i++) out->rgba8[i * 4 + 3] = 255;
    free(row);
    return true;
bad_row:
    free(row);
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo Iris danificado."));
    return false;
}

// ---------------------------------------------------------------------------
// Photoshop (the merged image)
// ---------------------------------------------------------------------------

static float lab_f(float t) { return t > 0.206893f ? t * t * t : (t - 16.0f / 116.0f) / 7.787f; }

bool image_decode_psd(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 26 || memcmp(d, "8BPS", 4) != 0) goto bad;
    int ver = be16(d + 4), nch = be16(d + 12), h = (int)be32(d + 14), w = (int)be32(d + 18);
    int depth = be16(d + 22), mode = be16(d + 24);
    if ((ver != 1 && ver != 2) || nch < 1 || (depth != 1 && depth != 8 && depth != 16 && depth != 32)) goto bad;
    size_t p = 26;
    if (p + 4 > n) goto bad;
    size_t cml = be32(d + p);
    const uint8_t* cmap = d + p + 4;
    p += 4 + cml;
    if (p + 4 > n) goto bad;
    p += 4 + be32(d + p); // image resources
    if (p + (ver == 2 ? 8 : 4) > n) goto bad;
    uint64_t lml = ver == 2 ? (uint64_t)be32(d + p) << 32 | be32(d + p + 4) : be32(d + p);
    p += (ver == 2 ? 8 : 4);
    if (lml > n - p) goto bad;
    // as OpenImageIO (what Blender reads PSD with): the merged image's extra channel is its transparency only when
    // the layer info's layer count is negative
    bool merged_alpha = false;
    {
        size_t li = ver == 2 ? 8 : 4;
        if (lml >= li + 2) merged_alpha = (int16_t)be16(d + p + li) < 0;
    }
    p += (size_t)lml;
    if (p + 2 > n) goto bad;
    int comp = be16(d + p);
    p += 2;
    int bps = depth == 1 ? 1 : depth / 8; // bytes per sample (1-bit: rows of bits)
    size_t row_bytes = depth == 1 ? ((size_t)w + 7) / 8 : (size_t)w * bps;
    int color = mode == 3 || mode == 9 ? 3 : mode == 4 ? 4 : 1; // RGB / Lab, CMYK, else one
    int use = nch < color ? nch : color;
    bool alpha = nch > color && merged_alpha;
    int take = use + (alpha ? 1 : 0);
    uint8_t* planes = malloc(row_bytes * (size_t)h * take + 1);
    if (!planes) {
        imgr_err(err, cap, N_("Memória insuficiente para a imagem."));
        return false;
    }
    if (comp == 0) {
        if (p + row_bytes * h * (size_t)take > n) goto bad_planes;
        memcpy(planes, d + p, row_bytes * h * (size_t)take);
    } else if (comp == 1) {
        size_t cw = ver == 2 ? 4 : 2, tbl = p;
        size_t data = p + cw * (size_t)nch * h;
        if (data > n) goto bad_planes;
        for (int c = 0; c < take; c++)
            for (int y = 0; y < h; y++) {
                size_t idx = (size_t)c * h + y;
                size_t len = ver == 2 ? be32(d + tbl + idx * 4) : be16(d + tbl + idx * 2);
                if (data + len > n || !imgr_packbits(d + data, len, planes + idx * row_bytes, row_bytes)) goto bad_planes;
                data += len;
            }
    } else if (comp == 2 || comp == 3) { // zip (with prediction): one zlib stream per channel
        imgr_err(err, cap, N_("Photoshop com a imagem composta em ZIP não é suportado."));
        free(planes);
        return false;
    } else {
        goto bad_planes;
    }
    bool fl = depth == 32; // 16 bits: rounded to 8 like PNG and TIFF; 32 bits: floats (linear)
    if (fl ? !imgr_allocf(out, w, h, err, cap) : !imgr_alloc8(out, w, h, err, cap)) {
        free(planes);
        return false;
    }
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float v[5] = { 0, 0, 0, 0, 1 };
            for (int c = 0; c < take; c++) {
                const uint8_t* s = planes + ((size_t)c * h + y) * row_bytes;
                float f;
                if (depth == 1) f = (s[x >> 3] >> (7 - (x & 7)) & 1) ? 0.0f : 1.0f; // 1 = black
                else if (depth == 8) f = s[x] / 255.0f;
                else if (depth == 16) f = be16(s + (size_t)x * 2) / 65535.0f;
                else {
                    uint32_t u = be32(s + (size_t)x * 4);
                    memcpy(&f, &u, sizeof f);
                }
                v[c < use ? c : 4] = f;
            }
            float rgb[3];
            if (mode == 2 && cmap && cml >= 768) { // indexed
                int i = (int)(v[0] * 255.0f + 0.5f);
                rgb[0] = cmap[i] / 255.0f, rgb[1] = cmap[256 + i] / 255.0f, rgb[2] = cmap[512 + i] / 255.0f;
            } else if (mode == 4) { // CMYK: stored inverted (1 = no ink)
                rgb[0] = v[0] * v[3], rgb[1] = v[1] * v[3], rgb[2] = v[2] * v[3];
            } else if (mode == 9) { // Lab (D50 -> D65 left out): L 0..100, a / b -128..127
                float L = v[0] * 100.0f, a = v[1] * 255.0f - 128.0f, b = v[2] * 255.0f - 128.0f;
                float fy = (L + 16.0f) / 116.0f, X = 0.9505f * lab_f(fy + a / 500.0f), Y = lab_f(fy), Z = 1.089f * lab_f(fy - b / 200.0f);
                float lr = 3.2406f * X - 1.5372f * Y - 0.4986f * Z, lg = -0.9689f * X + 1.8758f * Y + 0.0415f * Z;
                float lb = 0.0557f * X - 0.2040f * Y + 1.0570f * Z;
                rgb[0] = srgb_encode(lr), rgb[1] = srgb_encode(lg), rgb[2] = srgb_encode(lb);
            } else if (use >= 3) {
                rgb[0] = v[0], rgb[1] = v[1], rgb[2] = v[2];
            } else {
                rgb[0] = rgb[1] = rgb[2] = v[0];
            }
            size_t i = (size_t)y * w + x;
            if (fl) {
                float* o = out->rgbaf + i * 4; // 32 bits: linear floats
                o[0] = rgb[0], o[1] = rgb[1], o[2] = rgb[2], o[3] = v[4];
            } else {
                uint8_t* o = out->rgba8 + i * 4;
                for (int k = 0; k < 3; k++) o[k] = (uint8_t)(fminf(fmaxf(rgb[k], 0.0f), 1.0f) * 255.0f + 0.5f);
                o[3] = (uint8_t)(fminf(fmaxf(v[4], 0.0f), 1.0f) * 255.0f + 0.5f);
            }
        }
    free(planes);
    return true;
bad_planes:
    free(planes);
bad:
    imgr_err(err, cap, N_("Arquivo Photoshop danificado."));
    return false;
}

// ---------------------------------------------------------------------------
// DPX and Cineon
// ---------------------------------------------------------------------------

// Reads n samples of `bits` bits from a DPX / Cineon element (packing 0: packed in 32-bit words, LSB first for DPX,
// MSB first for Cineon; 1 / 2: filled, method A (samples at the top of their word) or B), into codes.
typedef struct BitIn {
    const uint8_t* d;
    size_t n, at;
    bool be;
} BitIn;

static uint32_t word32(const BitIn* b, size_t at) {
    if (at + 4 > b->n) return 0;
    return b->be ? be32(b->d + at) : le32(b->d + at);
}

static bool dpx_samples(const uint8_t* d, size_t n, size_t off, bool be, int bits, int packing, size_t count, bool lsb_first,
                        uint32_t* codes) {
    BitIn b = { d, n, off, be };
    if (bits == 8) {
        if (off + count > n) return false;
        for (size_t i = 0; i < count; i++) codes[i] = d[off + i];
        return true;
    }
    if (bits == 16) {
        if (off + count * 2 > n) return false;
        for (size_t i = 0; i < count; i++) codes[i] = be ? be16(d + off + i * 2) : le16(d + off + i * 2);
        return true;
    }
    if (bits == 10 && packing != 0) { // three samples in a 32-bit word: bits 22, 12, 2 (method A) or 20, 10, 0 (B)
        int base = packing == 1 ? 2 : 0;
        for (size_t i = 0; i < count; i++) {
            uint32_t wd = word32(&b, off + (i / 3) * 4);
            if (off + (i / 3) * 4 + 4 > n) return false;
            codes[i] = (wd >> (base + 10 * (2 - (int)(i % 3)))) & 0x3ff;
        }
        return true;
    }
    if (bits == 12 && packing != 0) { // one sample in 16 bits, at the top (A) or the bottom (B)
        if (off + count * 2 > n) return false;
        for (size_t i = 0; i < count; i++) {
            uint16_t v = be ? be16(d + off + i * 2) : le16(d + off + i * 2);
            codes[i] = packing == 1 ? v >> 4 : v & 0xfff;
        }
        return true;
    }
    // packed: a stream of bits across 32-bit words
    for (size_t i = 0; i < count; i++) {
        size_t bit = i * (size_t)bits;
        uint32_t v = 0;
        for (int k = 0; k < bits; k++, bit++) {
            size_t wi = bit / 32;
            int bi = (int)(bit % 32);
            if (off + wi * 4 + 4 > n) return false;
            uint32_t wd = word32(&b, off + wi * 4);
            int sh = lsb_first ? bi : 31 - bi;
            uint32_t one = (wd >> sh) & 1;
            v = lsb_first ? v | one << k : v << 1 | one;
        }
        codes[i] = v;
    }
    return true;
}

bool image_decode_dpx(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 1664) goto bad;
    bool be = memcmp(d, "SDPX", 4) == 0;
    uint32_t (*r32)(const uint8_t*) = be ? be32 : le32;
    uint16_t (*r16)(const uint8_t*) = be ? be16 : le16;
    int w = (int)r32(d + 772), h = (int)r32(d + 776);
    int desc = d[800], bits = d[803], packing = r16(d + 804), enc = r16(d + 806);
    size_t off = r32(d + 808);
    if (off == 0 || off == 0xffffffffu) off = r32(d + 4);
    if (enc != 0) {
        imgr_err(err, cap, N_("DPX com RLE não é suportado."));
        return false;
    }
    int nc = desc == 50 ? 3 : desc == 51 || desc == 52 ? 4 : desc == 6 || desc == 1 || desc == 4 ? 1 : 0;
    if (!nc || (bits != 8 && bits != 10 && bits != 12 && bits != 16)) {
        imgr_err(err, cap, N_("Tipo de DPX não suportado."));
        return false;
    }
    if (!imgr_allocf(out, w, h, err, cap)) return false;
    size_t per_line = (size_t)w * nc;
    // rows start on 32-bit words (the samples of a line pack into whole words)
    size_t line_bytes = bits == 8 ? per_line : bits == 16 ? per_line * 2
                      : bits == 10 && packing ? (per_line + 2) / 3 * 4
                      : bits == 12 && packing ? per_line * 2 : (per_line * bits + 31) / 32 * 4;
    if (bits == 8) line_bytes = (per_line + 3) / 4 * 4;
    uint32_t* codes = malloc(sizeof(uint32_t) * per_line);
    if (!codes) goto bad_free;
    float maxv = (float)((1u << bits) - 1);
    for (int y = 0; y < h; y++) {
        // 8-bit DPX of Blender has no padding between lines (measured): a line of whole words otherwise
        size_t lb = bits == 8 ? per_line : line_bytes;
        if (!dpx_samples(d, n, off + lb * y, be, bits, packing, per_line, true, codes)) {
            free(codes);
            goto bad_free;
        }
        for (int x = 0; x < w; x++) {
            float* o = out->rgbaf + ((size_t)y * w + x) * 4;
            const uint32_t* c = codes + (size_t)x * nc;
            if (nc == 1) o[0] = o[1] = o[2] = c[0] / maxv, o[3] = 1.0f;
            else if (desc == 52) o[3] = c[0] / maxv, o[2] = c[1] / maxv, o[1] = c[2] / maxv, o[0] = c[3] / maxv;
            else {
                o[0] = c[0] / maxv, o[1] = c[1] / maxv, o[2] = c[2] / maxv;
                o[3] = nc == 4 ? c[3] / maxv : 1.0f;
            }
        }
    }
    free(codes);
    return true;
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo DPX danificado."));
    return false;
}

// Cineon's printing density codes back to the value Blender wrote (getLogToLinLut: film gamma 0.6, density step 0.002,
// black 95, white 685 of 1023), which is display referred: decoded through the sRGB curve into linear.
static float cineon_to_linear(uint32_t code, int bits) {
    float v = (float)code * 1023.0f / (float)((1u << bits) - 1);
    const float black = 95.0f, white = 685.0f, step = 2.048f / 1023.0f / 0.6f;
    float gain = 1.0f / (1.0f - powf(10.0f, (black - white) * step));
    float offset = gain - 1.0f;
    float x = powf(10.0f, (v - white) * step) * gain - offset;
    x = x < 0.0f ? 0.0f : x;
    return x <= 0.04045f ? x / 12.92f : powf((x + 0.055f) / 1.055f, 2.4f);
}

bool image_decode_cineon(const uint8_t* d, size_t n, ImageDecoded* out, char* err, size_t cap) {
    if (n < 1024) goto bad;
    size_t off = be32(d + 4);
    int nc = d[193];
    if (nc < 1 || nc > 8) goto bad;
    int bits = d[196 + 2];
    int w = (int)be32(d + 196 + 4), h = (int)be32(d + 196 + 8);
    int packing = d[681];
    if (bits != 8 && bits != 10 && bits != 12 && bits != 16) {
        imgr_err(err, cap, N_("Tipo de Cineon não suportado."));
        return false;
    }
    int use = nc >= 3 ? 3 : 1;
    if (!imgr_allocf(out, w, h, err, cap)) return false;
    size_t per_line = (size_t)w * nc;
    uint32_t* codes = malloc(sizeof(uint32_t) * per_line);
    if (!codes) goto bad_free;
    // packing 5: 10 bits filled into 32-bit words (three samples, method A); 0: packed MSB first
    size_t line_bytes = bits == 10 && packing == 5 ? (per_line + 2) / 3 * 4 : bits == 8 ? per_line : bits == 16 ? per_line * 2
                                                                                                     : (per_line * bits + 31) / 32 * 4;
    for (int y = 0; y < h; y++) {
        if (!dpx_samples(d, n, off + line_bytes * y, true, bits, bits == 10 && packing == 5 ? 1 : 0, per_line, false, codes)) {
            free(codes);
            goto bad_free;
        }
        for (int x = 0; x < w; x++) {
            float* o = out->rgbaf + ((size_t)y * w + x) * 4;
            const uint32_t* c = codes + (size_t)x * nc;
            if (use == 1) o[0] = o[1] = o[2] = cineon_to_linear(c[0], bits);
            else o[0] = cineon_to_linear(c[0], bits), o[1] = cineon_to_linear(c[1], bits), o[2] = cineon_to_linear(c[2], bits);
            o[3] = 1.0f;
        }
    }
    free(codes);
    return true;
bad_free:
    image_decoded_free(out);
bad:
    imgr_err(err, cap, N_("Arquivo Cineon danificado."));
    return false;
}

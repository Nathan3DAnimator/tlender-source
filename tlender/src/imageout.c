// Render output settings and the image writers (imageout.h). EXR in imageout_exr.c, JPEG 2000 in imageout_jp2.c,
// WebP in imageout_webp.c, the JPEG encoder in image_jpeg_enc.c.
#include "imageout_internal.h"
#include "i18n.h"
#include "io_fbx_internal.h"
#include "platform.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- Settings ------------------------------------------------------------------------------------------------------
void output_settings_default(OutputSettings* o) {
    memset(o, 0, sizeof *o);
    snprintf(o->filepath, sizeof o->filepath, "//render/"); // Blender 4.2+ ("/tmp/" before)
    o->use_file_extension = true;
    o->use_overwrite = true;
    o->file_format = IMF_PNG;
    o->color_mode = IMC_RGBA;
    o->color_depth = 8;
    o->compression = 15;
    o->quality = 90;
    o->exr_codec = EXR_ZIP;
    o->tiff_codec = TIFF_DEFLATE;
    o->jpeg2k_codec = JP2_JP2;
    o->cineon_black = 95;
    o->cineon_white = 685;
    o->cineon_gamma = 1.7f;
    o->video_container = VID_MPEG4;
    o->video_codec = VCODEC_H264;
    o->video_quality = VQ_MEDIUM;
    o->video_speed = VSPEED_GOOD;
    o->video_bitrate = 6000;
    o->video_gop = 18;
    o->audio_codec = 1;     // AAC (Blender's default is No Audio: Tlender writes the sound when the scene has any)
    o->audio_bitrate = 192;
    o->audio_channels = 2;
    o->audio_mixrate = 48000;
}

static const char* const IMF_IDS[IMF_COUNT] = { "PNG",  "JPEG",      "BMP",  "TARGA",    "TARGA_RAW",
                                                "TIFF", "OPEN_EXR",  "OPEN_EXR_MULTILAYER", "HDR",
                                                "IRIS", "CINEON",    "DPX",  "JPEG2000", "WEBP", "FFMPEG" };
static const char* const IMF_LABELS[IMF_COUNT] = {
    N_("PNG"), N_("JPEG"), N_("BMP"), N_("Targa"), N_("Targa Raw"), N_("TIFF"), N_("OpenEXR"),
    N_("OpenEXR MultiLayer"), N_("Radiance HDR"), N_("Iris"), N_("Cineon"), N_("DPX"), N_("JPEG 2000"), N_("WebP"),
    N_("FFmpeg Video"),
};

const char* imf_blender_id(int f) { return f >= 0 && f < IMF_COUNT ? IMF_IDS[f] : "PNG"; }
int imf_from_blender_id(const char* id) {
    for (int i = 0; i < IMF_COUNT; i++)
        if (strcmp(id, IMF_IDS[i]) == 0) return i;
    return -1;
}
const char* imf_label(int f) { return f >= 0 && f < IMF_COUNT ? IMF_LABELS[f] : IMF_LABELS[0]; }
bool imf_is_video(int f) { return f == IMF_FFMPEG; }
bool imf_is_float(int f) {
    return f == IMF_OPEN_EXR || f == IMF_OPEN_EXR_MULTILAYER || f == IMF_HDR || f == IMF_CINEON || f == IMF_DPX;
}

const char* imf_extension(int f, const OutputSettings* o) {
    switch (f) {
    case IMF_PNG: return ".png";
    case IMF_JPEG: return ".jpg";
    case IMF_BMP: return ".bmp";
    case IMF_TARGA:
    case IMF_TARGA_RAW: return ".tga";
    case IMF_TIFF: return ".tif";
    case IMF_OPEN_EXR:
    case IMF_OPEN_EXR_MULTILAYER: return ".exr";
    case IMF_HDR: return ".hdr";
    case IMF_IRIS: return ".rgb";
    case IMF_CINEON: return ".cin";
    case IMF_DPX: return ".dpx";
    case IMF_JPEG2000: return o && o->jpeg2k_codec == JP2_J2K ? ".j2c" : ".jp2";
    case IMF_WEBP: return ".webp";
    default: return "";
    }
}

// Blender's rna_ImageFormatSettings color modes and depths per format
bool imf_has_color_mode(int f, int mode) {
    switch (f) {
    case IMF_JPEG:
    case IMF_HDR:
    case IMF_BMP: return mode != IMC_RGBA;
    case IMF_CINEON: return mode == IMC_RGB;
    case IMF_FFMPEG: return mode != IMC_BW;
    default: return mode >= IMC_BW && mode <= IMC_RGBA;
    }
}

bool imf_has_depth(int f, int d) {
    switch (f) {
    case IMF_PNG:
    case IMF_TIFF: return d == 8 || d == 16;
    case IMF_OPEN_EXR:
    case IMF_OPEN_EXR_MULTILAYER: return d == 16 || d == 32;
    case IMF_HDR: return d == 32;
    case IMF_CINEON: return d == 10;
    case IMF_DPX: return d == 8 || d == 10 || d == 12 || d == 16;
    case IMF_JPEG2000: return d == 8 || d == 12 || d == 16;
    default: return d == 8;
    }
}

int imf_default_depth(int f) {
    switch (f) {
    case IMF_OPEN_EXR:
    case IMF_OPEN_EXR_MULTILAYER: return 16;
    case IMF_HDR: return 32;
    case IMF_CINEON: return 10;
    case IMF_DPX: return 10;
    default: return 8;
    }
}

void output_settings_validate(OutputSettings* o) {
    if (o->file_format < 0 || o->file_format >= IMF_COUNT) o->file_format = IMF_PNG;
    if (!imf_has_depth(o->file_format, o->color_depth)) o->color_depth = imf_default_depth(o->file_format);
    if (!imf_has_color_mode(o->file_format, o->color_mode))
        o->color_mode = imf_has_color_mode(o->file_format, IMC_RGBA) && o->color_mode == IMC_RGBA ? IMC_RGBA : IMC_RGB;
    if (o->compression < 0) o->compression = 0;
    if (o->compression > 100) o->compression = 100;
    if (o->quality < 0) o->quality = 0;
    if (o->quality > 100) o->quality = 100;
    if (o->exr_codec < 0 || o->exr_codec >= EXR_CODEC_COUNT) o->exr_codec = EXR_ZIP;
    if (o->tiff_codec < 0 || o->tiff_codec >= TIFF_CODEC_COUNT) o->tiff_codec = TIFF_DEFLATE;
    if (o->video_container < 0 || o->video_container >= VID_CONTAINER_COUNT) o->video_container = VID_MPEG4;
    if (o->video_codec < 0 || o->video_codec >= VCODEC_COUNT) o->video_codec = VCODEC_H264;
    if (o->video_quality < 0 || o->video_quality >= VQ_COUNT) o->video_quality = VQ_MEDIUM;
    if (o->video_gop < 1) o->video_gop = 1;
}

// --- Paths ---------------------------------------------------------------------------------------------------------
// Blender's "//" (relative to the .blend) made absolute against blend_dir
static void absolute_output(const char* fp, const char* blend_dir, char* path, size_t cap) {
    if (fp[0] == '/' && fp[1] == '/') {
        const char* dir = blend_dir && blend_dir[0] ? blend_dir : ".";
        size_t dl = strlen(dir);
        bool slash = dl && (dir[dl - 1] == '/' || dir[dl - 1] == '\\');
        snprintf(path, cap, "%s%s%s", dir, slash ? "" : "/", fp + 2);
    } else {
        snprintf(path, cap, "%s", fp);
    }
}

void output_frame_path(const OutputSettings* o, const char* blend_dir, int frame, char* out, size_t cap) {
    char path[TL_OUTPUT_PATH_LEN * 2 + 16];
    absolute_output(o->filepath, blend_dir, path, sizeof path);
    // the last run of '#' in the file name part (BLI_path_frame), else 4 digits appended
    const char* name = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    char* run_end = NULL;
    int run = 0;
    for (char* p = (char*)name; *p; p++) {
        if (*p == '#') {
            int n = 1;
            while (p[n] == '#') n++;
            run_end = p + n;
            run = n;
            p += n - 1;
        }
    }
    char res[sizeof path + 32];
    if (run_end) {
        size_t pre = (size_t)(run_end - run - path);
        snprintf(res, sizeof res, "%.*s%0*d%s", (int)pre, path, run, frame, run_end);
    } else {
        snprintf(res, sizeof res, "%s%04d", path, frame);
    }
    if (o->use_file_extension) {
        const char* ext = imf_is_video(o->file_format) ? "" : imf_extension(o->file_format, o);
        size_t rl = strlen(res), el = strlen(ext);
        bool has = rl >= el && el && _strnicmp(res + rl - el, ext, el) == 0;
        if (!has && el) snprintf(res + rl, sizeof res - rl, "%s", ext);
    }
    snprintf(out, cap, "%s", res);
}

// --- Buffers -------------------------------------------------------------------------------------------------------
void ob_put(OBuf* b, const void* d, size_t n) {
    if (b->fail || n == 0) return;
    if (b->n + n > b->cap) {
        size_t cap = b->cap ? b->cap * 2 : 65536;
        while (cap < b->n + n) cap *= 2;
        uint8_t* np = realloc(b->p, cap);
        if (!np) {
            b->fail = true;
            return;
        }
        b->p = np;
        b->cap = cap;
    }
    memcpy(b->p + b->n, d, n);
    b->n += n;
}
void ob_u8(OBuf* b, int v) {
    uint8_t c = (uint8_t)v;
    ob_put(b, &c, 1);
}
void ob_u16le(OBuf* b, int v) {
    uint8_t c[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    ob_put(b, c, 2);
}
void ob_u32le(OBuf* b, uint32_t v) {
    uint8_t c[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    ob_put(b, c, 4);
}
void ob_u16be(OBuf* b, int v) {
    uint8_t c[2] = { (uint8_t)(v >> 8), (uint8_t)v };
    ob_put(b, c, 2);
}
void ob_u32be(OBuf* b, uint32_t v) {
    uint8_t c[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
    ob_put(b, c, 4);
}
void ob_f32le(OBuf* b, float v) {
    uint32_t u;
    memcpy(&u, &v, 4);
    ob_u32le(b, u);
}
void ob_zero(OBuf* b, size_t n) {
    static const uint8_t z[256];
    while (n > 0) {
        size_t k = n < sizeof z ? n : sizeof z;
        ob_put(b, z, k);
        n -= k;
    }
}

uint8_t* ob_zlib(const uint8_t* in, size_t n, bool compress, size_t* out_len) {
    if (compress) return fbx_deflate(in, n, out_len);
    size_t blocks = n / 65535 + 1;
    uint8_t* o = malloc(n + blocks * 5 + 6);
    if (!o) return NULL;
    size_t k = 0;
    o[k++] = 0x78;
    o[k++] = 0x01;
    size_t pos = 0;
    do {
        size_t len = n - pos < 65535 ? n - pos : 65535;
        o[k++] = pos + len >= n ? 1 : 0;
        o[k++] = (uint8_t)len;
        o[k++] = (uint8_t)(len >> 8);
        o[k++] = (uint8_t)~len;
        o[k++] = (uint8_t)(~len >> 8);
        memcpy(o + k, in + pos, len);
        k += len;
        pos += len;
    } while (pos < n);
    uint32_t a = fbx_adler32(in, n);
    o[k++] = (uint8_t)(a >> 24);
    o[k++] = (uint8_t)(a >> 16);
    o[k++] = (uint8_t)(a >> 8);
    o[k++] = (uint8_t)a;
    *out_len = k;
    return o;
}

int imo_comps(int mode) { return mode == IMC_BW ? 1 : mode == IMC_RGB ? 3 : 4; }

float* imo_samples(const OutImage* im, int comps, bool linear) {
    size_t n = (size_t)im->w * im->h;
    float* s = malloc(n * comps * sizeof(float));
    if (!s) return NULL;
    const float* src = linear ? im->linear : im->display;
    for (size_t i = 0; i < n; i++) {
        const float* c = src + i * 3;
        float* d = s + i * comps;
        if (comps == 1) {
            d[0] = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; // the config's luma (IMB_color_to_bw)
        } else {
            d[0] = c[0];
            d[1] = c[1];
            d[2] = c[2];
            if (comps == 4) d[3] = im->alpha ? im->alpha[i] : 1.0f;
        }
    }
    return s;
}

static inline int q8(float v) { return v <= 0.0f ? 0 : v >= 1.0f ? 255 : (int)(v * 255.0f + 0.5f); }
static inline int qn(float v, int maxv) { return v <= 0.0f ? 0 : v >= 1.0f ? maxv : (int)(v * maxv + 0.5f); }

uint16_t imo_float_to_half(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t sign = (x >> 16) & 0x8000;
    int32_t e = (int32_t)((x >> 23) & 0xFF) - 127 + 15;
    uint32_t m = x & 0x7FFFFF;
    if (((x >> 23) & 0xFF) == 0xFF) return (uint16_t)(sign | 0x7C00 | (m ? 0x200 : 0)); // inf / nan
    if (e >= 31) return (uint16_t)(sign | 0x7C00);
    if (e <= 0) {
        if (e < -10) return (uint16_t)sign;
        m |= 0x800000;
        int shift = 14 - e;
        uint32_t half = m >> shift;
        uint32_t rem = m & ((1u << shift) - 1), mid = 1u << (shift - 1);
        if (rem > mid || (rem == mid && (half & 1))) half++;
        return (uint16_t)(sign | half);
    }
    uint32_t h = sign | ((uint32_t)e << 10) | (m >> 13);
    uint32_t rem = m & 0x1FFF;
    if (rem > 0x1000 || (rem == 0x1000 && (h & 1))) h++; // round to nearest even (may carry into the exponent)
    return (uint16_t)h;
}

// --- PNG -----------------------------------------------------------------------------------------------------------
static uint32_t g_crc[256];
static void crc_init(void) {
    if (g_crc[1]) return;
    for (uint32_t n = 0; n < 256; n++) {
        uint32_t c = n;
        for (int k = 0; k < 8; k++) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
        g_crc[n] = c;
    }
}
static uint32_t crc32_buf(uint32_t crc, const uint8_t* p, size_t n) {
    for (size_t i = 0; i < n; i++) crc = g_crc[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
    return crc;
}

static void png_chunk(OBuf* b, const char* type, const uint8_t* d, size_t n) {
    ob_u32be(b, (uint32_t)n);
    ob_put(b, type, 4);
    ob_put(b, d, n);
    uint32_t c = crc32_buf(0xFFFFFFFFu, (const uint8_t*)type, 4);
    c = crc32_buf(c, d, n) ^ 0xFFFFFFFFu;
    ob_u32be(b, c);
}

static inline int paeth(int a, int b, int c) {
    int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

// pix: rows of comps samples, 8-bit or 16-bit big endian (depth)
uint8_t* png_encode(const uint8_t* pix, int w, int h, int comps, int depth, int compression, size_t* out_len) {
    crc_init();
    int bpp = comps * depth / 8;
    size_t stride = (size_t)w * bpp;
    uint8_t* filt = malloc((stride + 1) * h);
    uint8_t* cand = malloc((stride + 1) * 5);
    if (!filt || !cand) {
        free(filt);
        free(cand);
        return NULL;
    }
    bool compress = compression > 10; // zlib level compression / 11 (Blender): level 0 stores
    for (int y = 0; y < h; y++) {
        const uint8_t* row = pix + y * stride;
        const uint8_t* up = y ? row - stride : NULL;
        uint8_t* dst = filt + y * (stride + 1);
        if (!compress) {
            dst[0] = 0;
            memcpy(dst + 1, row, stride);
            continue;
        }
        // adaptive filter: the one with the smallest sum of |signed bytes| (the PNG spec's heuristic)
        long best = -1;
        int best_f = 0;
        for (int f = 0; f < 5; f++) {
            uint8_t* c = cand + f * (stride + 1);
            c[0] = (uint8_t)f;
            long sum = 0;
            for (size_t i = 0; i < stride; i++) {
                int a = i >= (size_t)bpp ? row[i - bpp] : 0, bb = up ? up[i] : 0,
                    cc = up && i >= (size_t)bpp ? up[i - bpp] : 0;
                int pred = f == 0 ? 0 : f == 1 ? a : f == 2 ? bb : f == 3 ? (a + bb) / 2 : paeth(a, bb, cc);
                uint8_t v = (uint8_t)(row[i] - pred);
                c[i + 1] = v;
                sum += v < 128 ? v : 256 - v;
            }
            if (best < 0 || sum < best) {
                best = sum;
                best_f = f;
            }
        }
        memcpy(dst, cand + best_f * (stride + 1), stride + 1);
    }
    free(cand);
    size_t zlen = 0;
    uint8_t* z = ob_zlib(filt, (stride + 1) * h, compress, &zlen);
    free(filt);
    if (!z) return NULL;
    OBuf b = { 0 };
    static const uint8_t sig[8] = { 137, 'P', 'N', 'G', 13, 10, 26, 10 };
    ob_put(&b, sig, 8);
    uint8_t ihdr[13] = { (uint8_t)(w >> 24), (uint8_t)(w >> 16), (uint8_t)(w >> 8), (uint8_t)w,
                         (uint8_t)(h >> 24), (uint8_t)(h >> 16), (uint8_t)(h >> 8), (uint8_t)h,
                         (uint8_t)depth, (uint8_t)(comps == 1 ? 0 : comps == 2 ? 4 : comps == 3 ? 2 : 6), 0, 0, 0 };
    png_chunk(&b, "IHDR", ihdr, 13);
    for (size_t pos = 0; pos < zlen; pos += 1 << 20) {
        size_t k = zlen - pos < (1u << 20) ? zlen - pos : (1u << 20);
        png_chunk(&b, "IDAT", z + pos, k);
    }
    png_chunk(&b, "IEND", NULL, 0);
    free(z);
    if (b.fail) {
        free(b.p);
        return NULL;
    }
    *out_len = b.n;
    return b.p;
}

static bool write_png(OBuf* b, const OutImage* im, const OutputSettings* o) {
    int comps = imo_comps(o->color_mode), depth = o->color_depth == 16 ? 16 : 8;
    float* s = imo_samples(im, comps, false);
    size_t n = (size_t)im->w * im->h * comps;
    uint8_t* pix = s ? malloc(n * (depth / 8)) : NULL;
    if (!pix) {
        free(s);
        return false;
    }
    for (size_t i = 0; i < n; i++) {
        if (depth == 8) {
            pix[i] = (uint8_t)q8(s[i]);
        } else {
            int v = qn(s[i], 65535);
            pix[i * 2] = (uint8_t)(v >> 8);
            pix[i * 2 + 1] = (uint8_t)v;
        }
    }
    free(s);
    size_t len = 0;
    uint8_t* png = png_encode(pix, im->w, im->h, comps, depth, o->compression, &len);
    free(pix);
    if (!png) return false;
    ob_put(b, png, len);
    free(png);
    return true;
}

// --- 8-bit helpers -------------------------------------------------------------------------------------------------
static uint8_t* samples_u8(const OutImage* im, int comps) {
    float* s = imo_samples(im, comps, false);
    if (!s) return NULL;
    size_t n = (size_t)im->w * im->h * comps;
    uint8_t* p = malloc(n);
    if (p)
        for (size_t i = 0; i < n; i++) p[i] = (uint8_t)q8(s[i]);
    free(s);
    return p;
}

static bool write_jpeg(OBuf* b, const OutImage* im, const OutputSettings* o) {
    int comps = o->color_mode == IMC_BW ? 1 : 3;
    uint8_t* p = samples_u8(im, comps);
    if (!p) return false;
    size_t len = 0;
    uint8_t* j = jpeg_encode(p, im->w, im->h, comps, o->quality, &len);
    free(p);
    if (!j) return false;
    ob_put(b, j, len);
    free(j);
    return true;
}

// --- BMP: 24-bit BGR, 8-bit grey palette, bottom row first ----------------------------------------------------------
static bool write_bmp(OBuf* b, const OutImage* im, const OutputSettings* o) {
    int comps = o->color_mode == IMC_BW ? 1 : 3;
    uint8_t* p = samples_u8(im, comps);
    if (!p) return false;
    int w = im->w, h = im->h;
    size_t row = ((size_t)w * comps + 3) & ~(size_t)3;
    size_t pal = comps == 1 ? 1024 : 0;
    size_t off = 14 + 40 + pal, size = off + row * h;
    ob_u8(b, 'B');
    ob_u8(b, 'M');
    ob_u32le(b, (uint32_t)size);
    ob_u32le(b, 0);
    ob_u32le(b, (uint32_t)off);
    ob_u32le(b, 40);
    ob_u32le(b, (uint32_t)w);
    ob_u32le(b, (uint32_t)h);
    ob_u16le(b, 1);
    ob_u16le(b, comps * 8);
    ob_u32le(b, 0);
    ob_u32le(b, (uint32_t)(row * h));
    ob_u32le(b, 2835); // 72 dpi
    ob_u32le(b, 2835);
    ob_u32le(b, comps == 1 ? 256 : 0);
    ob_u32le(b, 0);
    for (int i = 0; i < (comps == 1 ? 256 : 0); i++) {
        uint8_t e[4] = { (uint8_t)i, (uint8_t)i, (uint8_t)i, 0 };
        ob_put(b, e, 4);
    }
    uint8_t* line = calloc(row, 1);
    for (int y = h - 1; y >= 0 && line; y--) {
        const uint8_t* s = p + (size_t)y * w * comps;
        for (int x = 0; x < w; x++) {
            if (comps == 1) {
                line[x] = s[x];
            } else {
                line[x * 3] = s[x * 3 + 2];
                line[x * 3 + 1] = s[x * 3 + 1];
                line[x * 3 + 2] = s[x * 3];
            }
        }
        ob_put(b, line, row);
    }
    bool ok = line != NULL;
    free(line);
    free(p);
    return ok;
}

// --- Targa: truecolor/grey, raw or RLE, bottom row first ------------------------------------------------------------
static bool write_tga(OBuf* b, const OutImage* im, const OutputSettings* o, bool rle) {
    int comps = imo_comps(o->color_mode);
    uint8_t* p = samples_u8(im, comps);
    if (!p) return false;
    int w = im->w, h = im->h;
    uint8_t hdr[18] = { 0 };
    hdr[2] = (uint8_t)((comps == 1 ? 3 : 2) + (rle ? 8 : 0));
    hdr[12] = (uint8_t)w;
    hdr[13] = (uint8_t)(w >> 8);
    hdr[14] = (uint8_t)h;
    hdr[15] = (uint8_t)(h >> 8);
    hdr[16] = (uint8_t)(comps * 8);
    hdr[17] = (uint8_t)(comps == 4 ? 8 : 0); // alpha bits, origin bottom left
    ob_put(b, hdr, 18);
    uint8_t* line = malloc((size_t)w * comps);
    for (int y = h - 1; y >= 0 && line; y--) {
        const uint8_t* s = p + (size_t)y * w * comps;
        for (int x = 0; x < w; x++) { // BGR(A)
            const uint8_t* c = s + x * comps;
            uint8_t* d = line + x * comps;
            if (comps == 1) d[0] = c[0];
            else {
                d[0] = c[2];
                d[1] = c[1];
                d[2] = c[0];
                if (comps == 4) d[3] = c[3];
            }
        }
        if (!rle) {
            ob_put(b, line, (size_t)w * comps);
            continue;
        }
        int x = 0; // packets never cross rows (the spec recommends it)
        while (x < w) {
            int run = 1;
            while (x + run < w && run < 128 && !memcmp(line + (x + run) * comps, line + x * comps, comps)) run++;
            if (run > 1) {
                ob_u8(b, 0x80 | (run - 1));
                ob_put(b, line + x * comps, comps);
                x += run;
                continue;
            }
            int lit = 1;
            while (x + lit < w && lit < 128 &&
                   !(x + lit + 1 < w && !memcmp(line + (x + lit) * comps, line + (x + lit + 1) * comps, comps)))
                lit++;
            ob_u8(b, lit - 1);
            ob_put(b, line + x * comps, (size_t)lit * comps);
            x += lit;
        }
    }
    bool ok = line != NULL;
    free(line);
    free(p);
    // TGA 2.0 footer (Blender writes it too)
    ob_zero(b, 8);
    ob_put(b, "TRUEVISION-XFILE.", 18);
    return ok;
}

// --- TIFF: strips, 8/16-bit, none/Deflate/LZW/PackBits ---------------------------------------------------------------
static uint8_t* lzw_encode(const uint8_t* in, size_t n, size_t* out_len) {
    // TIFF LZW: MSB-first codes, Clear 256, EOI 257, the code width grows one code early ("early change")
    enum { HASH = 1 << 14 };
    int32_t* hkey = malloc(HASH * sizeof(int32_t));
    int16_t* hval = malloc(HASH * sizeof(int16_t));
    OBuf o = { 0 };
    if (!hkey || !hval) {
        free(hkey);
        free(hval);
        return NULL;
    }
    uint32_t buf = 0;
    int cnt = 0, width = 9, next = 258;
#define LZW_PUT(code)                                                                                                 \
    do {                                                                                                               \
        buf = (buf << width) | (uint32_t)(code);                                                                       \
        cnt += width;                                                                                                  \
        while (cnt >= 8) {                                                                                             \
            ob_u8(&o, (int)(buf >> (cnt - 8)) & 255);                                                                  \
            cnt -= 8;                                                                                                  \
        }                                                                                                              \
    } while (0)
    memset(hkey, -1, HASH * sizeof(int32_t));
    LZW_PUT(256);
    int prefix = n ? in[0] : -1;
    for (size_t i = 1; i < n; i++) {
        int c = in[i];
        int32_t key = (prefix << 8) | c;
        uint32_t hsh = ((uint32_t)key * 2654435761u) >> 18;
        int found = -1;
        while (hkey[hsh] != -1) {
            if (hkey[hsh] == key) {
                found = hval[hsh];
                break;
            }
            hsh = (hsh + 1) & (HASH - 1);
        }
        if (found >= 0) {
            prefix = found;
            continue;
        }
        LZW_PUT(prefix);
        hkey[hsh] = key;
        hval[hsh] = (int16_t)next++;
        if (next == 512) width = 10;
        else if (next == 1024) width = 11;
        else if (next == 2048) width = 12;
        if (next == 4094) { // table full: clear (libtiff: CODE_MAX - 1)
            LZW_PUT(256);
            memset(hkey, -1, HASH * sizeof(int32_t));
            next = 258;
            width = 9;
        }
        prefix = c;
    }
    if (prefix >= 0) {
        LZW_PUT(prefix);
        next++;
        if (next == 512) width = 10;
        else if (next == 1024) width = 11;
        else if (next == 2048) width = 12;
    }
    LZW_PUT(257);
    if (cnt > 0) ob_u8(&o, (int)(buf << (8 - cnt)) & 255);
#undef LZW_PUT
    free(hkey);
    free(hval);
    if (o.fail) {
        free(o.p);
        return NULL;
    }
    *out_len = o.n;
    return o.p;
}

static uint8_t* packbits_encode(const uint8_t* in, size_t n, size_t row, size_t* out_len) {
    OBuf o = { 0 };
    for (size_t r = 0; r < n; r += row) { // runs stay inside a row (TIFF's rule)
        const uint8_t* s = in + r;
        size_t len = n - r < row ? n - r : row, i = 0;
        while (i < len) {
            size_t run = 1;
            while (i + run < len && run < 128 && s[i + run] == s[i]) run++;
            if (run > 1) {
                ob_u8(&o, (int)(257 - run));
                ob_u8(&o, s[i]);
                i += run;
                continue;
            }
            size_t lit = 1;
            while (i + lit < len && lit < 128 && !(i + lit + 1 < len && s[i + lit] == s[i + lit + 1])) lit++;
            ob_u8(&o, (int)(lit - 1));
            ob_put(&o, s + i, lit);
            i += lit;
        }
    }
    if (o.fail) {
        free(o.p);
        return NULL;
    }
    *out_len = o.n;
    return o.p;
}

static void tiff_tag(OBuf* b, int tag, int type, uint32_t count, uint32_t value) {
    ob_u16le(b, tag);
    ob_u16le(b, type);
    ob_u32le(b, count);
    if (type == 3 && count == 1) {
        ob_u16le(b, (int)value);
        ob_u16le(b, 0);
    } else {
        ob_u32le(b, value);
    }
}

static bool write_tiff(OBuf* b, const OutImage* im, const OutputSettings* o) {
    int comps = imo_comps(o->color_mode), depth = o->color_depth == 16 ? 16 : 8;
    float* s = imo_samples(im, comps, false);
    if (!s) return false;
    int w = im->w, h = im->h;
    size_t row = (size_t)w * comps * (depth / 8);
    int rows_per_strip = (int)(65536 / row);
    if (rows_per_strip < 1) rows_per_strip = 1;
    if (rows_per_strip > h) rows_per_strip = h;
    int strips = (h + rows_per_strip - 1) / rows_per_strip;
    uint32_t* offs = malloc(strips * sizeof(uint32_t));
    uint32_t* lens = malloc(strips * sizeof(uint32_t));
    uint8_t* raw = malloc(row * rows_per_strip);
    if (!offs || !lens || !raw) {
        free(s);
        free(offs);
        free(lens);
        free(raw);
        return false;
    }
    ob_put(b, "II*\0", 4);
    ob_u32le(b, 0); // IFD offset, patched below
    bool ok = true;
    for (int st = 0; st < strips && ok; st++) {
        int y0 = st * rows_per_strip, y1 = y0 + rows_per_strip < h ? y0 + rows_per_strip : h;
        size_t n = row * (y1 - y0);
        const float* src = s + (size_t)y0 * w * comps;
        for (size_t i = 0; i < n / (depth / 8); i++) {
            if (depth == 8) {
                raw[i] = (uint8_t)q8(src[i]);
            } else {
                int v = qn(src[i], 65535);
                raw[i * 2] = (uint8_t)v;
                raw[i * 2 + 1] = (uint8_t)(v >> 8);
            }
        }
        uint8_t* enc = NULL;
        size_t elen = n;
        if (o->tiff_codec == TIFF_DEFLATE) enc = fbx_deflate(raw, n, &elen);
        else if (o->tiff_codec == TIFF_LZW) enc = lzw_encode(raw, n, &elen);
        else if (o->tiff_codec == TIFF_PACKBITS) enc = packbits_encode(raw, n, row, &elen);
        if (o->tiff_codec != TIFF_NONE && !enc) ok = false;
        offs[st] = (uint32_t)b->n;
        lens[st] = (uint32_t)elen;
        ob_put(b, enc ? enc : raw, elen);
        free(enc);
        if (b->n & 1) ob_u8(b, 0);
    }
    free(raw);
    free(s);
    // out-of-line values: BitsPerSample, strip tables, resolutions
    uint32_t bps_off = (uint32_t)b->n;
    for (int c = 0; c < comps; c++) ob_u16le(b, depth);
    uint32_t off_off = (uint32_t)b->n;
    for (int i = 0; i < strips; i++) ob_u32le(b, offs[i]);
    uint32_t len_off = (uint32_t)b->n;
    for (int i = 0; i < strips; i++) ob_u32le(b, lens[i]);
    uint32_t res_off = (uint32_t)b->n;
    ob_u32le(b, 72);
    ob_u32le(b, 1);
    uint32_t ifd = (uint32_t)b->n;
    int ntags = 13 + (comps == 4 ? 1 : 0);
    ob_u16le(b, ntags);
    static const int CODES[TIFF_CODEC_COUNT] = { 1, 8, 5, 32773 };
    tiff_tag(b, 256, 4, 1, (uint32_t)w);
    tiff_tag(b, 257, 4, 1, (uint32_t)h);
    tiff_tag(b, 258, 3, comps, comps == 1 ? (uint32_t)depth : comps <= 2 ? (uint32_t)(depth | depth << 16) : bps_off);
    tiff_tag(b, 259, 3, 1, (uint32_t)CODES[o->tiff_codec]);
    tiff_tag(b, 262, 3, 1, comps == 1 ? 1 : 2);
    tiff_tag(b, 273, 4, strips, strips == 1 ? offs[0] : off_off);
    tiff_tag(b, 274, 3, 1, 1); // top left
    tiff_tag(b, 277, 3, 1, (uint32_t)comps);
    tiff_tag(b, 278, 4, 1, (uint32_t)rows_per_strip);
    tiff_tag(b, 279, 4, strips, strips == 1 ? lens[0] : len_off);
    tiff_tag(b, 282, 5, 1, res_off);
    tiff_tag(b, 283, 5, 1, res_off);
    tiff_tag(b, 284, 3, 1, 1);
    if (comps == 4) tiff_tag(b, 338, 3, 1, 2); // unassociated alpha
    ob_u32le(b, 0);
    free(offs);
    free(lens);
    if (b->fail) return false;
    b->p[4] = (uint8_t)ifd;
    b->p[5] = (uint8_t)(ifd >> 8);
    b->p[6] = (uint8_t)(ifd >> 16);
    b->p[7] = (uint8_t)(ifd >> 24);
    return ok;
}

// --- Radiance HDR: RGBE, new-style RLE scanlines, top row first -------------------------------------------------------
static void rgbe(const float* c, uint8_t out[4]) {
    float v = c[0] > c[1] ? c[0] : c[1];
    if (c[2] > v) v = c[2];
    if (v < 1e-32f) {
        out[0] = out[1] = out[2] = out[3] = 0;
        return;
    }
    int e;
    float m = frexpf(v, &e) * 256.0f / v;
    for (int k = 0; k < 3; k++) out[k] = (uint8_t)(c[k] > 0.0f ? c[k] * m : 0.0f);
    out[3] = (uint8_t)(e + 128);
}

static bool write_hdr(OBuf* b, const OutImage* im, const OutputSettings* o) {
    float* s = imo_samples(im, 3, true);
    if (!s) return false;
    if (o->color_mode == IMC_BW)
        for (size_t i = 0; i < (size_t)im->w * im->h; i++) {
            float* c = s + i * 3;
            c[0] = c[1] = c[2] = 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2];
        }
    char hdr[160];
    int n = snprintf(hdr, sizeof hdr, "#?RADIANCE\n# Written by Tlender\nEXPOSURE=1.0\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n",
                     im->h, im->w);
    ob_put(b, hdr, (size_t)n);
    int w = im->w;
    uint8_t* line = malloc((size_t)w * 4);
    for (int y = 0; y < im->h && line; y++) {
        for (int x = 0; x < w; x++) rgbe(s + ((size_t)y * w + x) * 3, line + x * 4);
        if (w < 8 || w > 32767) {
            ob_put(b, line, (size_t)w * 4);
            continue;
        }
        uint8_t start[4] = { 2, 2, (uint8_t)(w >> 8), (uint8_t)w };
        ob_put(b, start, 4);
        for (int c = 0; c < 4; c++) { // each component run-length encoded on its own
            int x = 0;
            while (x < w) {
                int run = 1;
                while (x + run < w && run < 127 && line[(x + run) * 4 + c] == line[x * 4 + c]) run++;
                if (run >= 3) {
                    ob_u8(b, 128 + run);
                    ob_u8(b, line[x * 4 + c]);
                    x += run;
                    continue;
                }
                int lit = 0;
                while (x + lit < w && lit < 128) {
                    if (x + lit + 2 < w && line[(x + lit) * 4 + c] == line[(x + lit + 1) * 4 + c] &&
                        line[(x + lit) * 4 + c] == line[(x + lit + 2) * 4 + c])
                        break;
                    lit++;
                }
                if (lit == 0) lit = 1;
                ob_u8(b, lit);
                for (int i = 0; i < lit; i++) ob_u8(b, line[(x + i) * 4 + c]);
                x += lit;
            }
        }
    }
    bool ok = line != NULL;
    free(line);
    free(s);
    return ok;
}

// --- Iris (SGI): 8-bit, RLE planes, bottom row first ------------------------------------------------------------------
static bool write_iris(OBuf* b, const OutImage* im, const OutputSettings* o) {
    int comps = imo_comps(o->color_mode);
    uint8_t* p = samples_u8(im, comps);
    if (!p) return false;
    int w = im->w, h = im->h;
    uint8_t hdr[512] = { 0 };
    hdr[0] = 0x01;
    hdr[1] = 0xDA; // magic 474
    hdr[2] = 1;    // RLE
    hdr[3] = 1;    // 1 byte per channel
    hdr[5] = comps == 1 ? 2 : 3;
    hdr[6] = (uint8_t)(w >> 8);
    hdr[7] = (uint8_t)w;
    hdr[8] = (uint8_t)(h >> 8);
    hdr[9] = (uint8_t)h;
    hdr[11] = (uint8_t)comps;
    hdr[19] = 255; // pixmax
    memcpy(hdr + 24, "Tlender", 7);
    ob_put(b, hdr, 512);
    size_t tables = (size_t)h * comps;
    size_t tab_pos = b->n;
    ob_zero(b, tables * 8);
    uint32_t* starts = malloc(tables * 4);
    uint32_t* lens = malloc(tables * 4);
    uint8_t* line = malloc((size_t)w);
    bool ok = starts && lens && line;
    for (int y = 0; y < h && ok; y++) // rows in order, the channels of each row together (as Blender writes)
        for (int c = 0; c < comps; c++) {
            const uint8_t* s = p + (size_t)(h - 1 - y) * w * comps; // file rows start at the bottom
            for (int x = 0; x < w; x++) line[x] = s[x * comps + c];
            size_t at = b->n;
            int x = 0;
            while (x < w) {
                int run = 1;
                while (x + run < w && run < 127 && line[x + run] == line[x]) run++;
                if (run >= 3) {
                    ob_u8(b, run);
                    ob_u8(b, line[x]);
                    x += run;
                    continue;
                }
                int lit = 0;
                while (x + lit < w && lit < 127) {
                    if (x + lit + 2 < w && line[x + lit] == line[x + lit + 1] && line[x + lit] == line[x + lit + 2])
                        break;
                    lit++;
                }
                if (lit == 0) lit = 1;
                ob_u8(b, 0x80 | lit);
                ob_put(b, line + x, (size_t)lit);
                x += lit;
            }
            ob_u8(b, 0);
            starts[(size_t)c * h + y] = (uint32_t)at;
            lens[(size_t)c * h + y] = (uint32_t)(b->n - at);
        }
    if (ok && !b->fail)
        for (size_t i = 0; i < tables; i++) {
            uint8_t* t = b->p + tab_pos + i * 4;
            t[0] = (uint8_t)(starts[i] >> 24);
            t[1] = (uint8_t)(starts[i] >> 16);
            t[2] = (uint8_t)(starts[i] >> 8);
            t[3] = (uint8_t)starts[i];
            t = b->p + tab_pos + tables * 4 + i * 4;
            t[0] = (uint8_t)(lens[i] >> 24);
            t[1] = (uint8_t)(lens[i] >> 16);
            t[2] = (uint8_t)(lens[i] >> 8);
            t[3] = (uint8_t)lens[i];
        }
    free(starts);
    free(lens);
    free(line);
    free(p);
    return ok;
}

// --- DPX and Cineon ------------------------------------------------------------------------------------------------
// Like Blender 5.x, both store the scene-linear values (clamped to 0..1, no view transform): DPX the code values
// themselves (its Log option only marks the header), Cineon the printing density of the sRGB-encoded value
// (logimage's getLinToLogLut: film gamma 0.6, 2.048 density over the code range, the black/white code values).
static float cineon_code(float lin, const OutputSettings* o) {
    float maxv = 1023.0f;
    float black = (float)(o->cineon_black > 0 ? o->cineon_black : 95);
    float white = (float)(o->cineon_white > 0 ? o->cineon_white : 685);
    float gamma = o->cineon_gamma > 0.0f ? o->cineon_gamma : 1.7f;
    float step = 2.048f / maxv / 0.6f;
    float gain = 1.0f / (1.0f - powf(10.0f, (black - white) * step * gamma / 1.7f));
    float offset = gain - 1.0f;
    float x = lin <= 0.0f ? 0.0f : lin >= 1.0f ? 1.0f : lin;
    x = x <= 0.0031308f ? 12.92f * x : 1.055f * powf(x, 1.0f / 2.4f) - 0.055f;
    x = (float)(int)(x * maxv + 0.5f) / maxv; // logimage's table index
    float code = white + log10f(powf((x + offset) / gain, 1.7f / gamma)) / step;
    return code / maxv;
}

static void put_str(uint8_t* p, size_t n, const char* s) {
    size_t l = strlen(s);
    memcpy(p, s, l < n ? l : n);
}
static void be32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}
static void bef(uint8_t* p, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    be32(p, u);
}
static void le32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static void le16(uint8_t* p, int v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void lef(uint8_t* p, float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    le32(p, u);
}

// One row of DPX samples, little endian, the packings Blender writes and reads: 8-bit bytes (rows not padded),
// 10-bit "filled method A" (3 per word at bits 22, 12 and 2), 12-bit packed (LSB first across words), 16-bit words.
static void dpx_row(OBuf* b, const float* s, size_t n, int depth) {
    int maxv = (1 << depth) - 1;
    if (depth == 10) {
        for (size_t i = 0; i < n; i += 3) {
            uint32_t word = 0;
            for (int k = 0; k < 3; k++) word |= (uint32_t)qn(i + k < n ? s[i + k] : 0.0f, 1023) << (22 - 10 * k);
            ob_u32le(b, word);
        }
    } else if (depth == 12) {
        uint64_t acc = 0;
        int bits = 0;
        for (size_t i = 0; i < n; i++) {
            acc |= (uint64_t)qn(s[i], maxv) << bits;
            bits += 12;
            while (bits >= 32) {
                ob_u32le(b, (uint32_t)acc);
                acc >>= 32;
                bits -= 32;
            }
        }
        if (bits > 0) ob_u32le(b, (uint32_t)acc);
    } else if (depth == 16) {
        for (size_t i = 0; i < n; i++) ob_u16le(b, qn(s[i], 65535));
    } else {
        for (size_t i = 0; i < n; i++) ob_u8(b, qn(s[i], 255));
        // rows follow each other without padding (Blender writes and reads 8-bit DPX so)
    }
}

static bool write_dpx(OBuf* b, const OutImage* im, const OutputSettings* o) {
    int comps = imo_comps(o->color_mode), depth = o->color_depth;
    if (depth != 8 && depth != 10 && depth != 12 && depth != 16) depth = 10;
    float* s = imo_samples(im, comps, true);
    if (!s) return false;
    int w = im->w, h = im->h;
    size_t nper = (size_t)w * comps;
    size_t row_bytes = depth == 10 ? (nper + 2) / 3 * 4
                     : depth == 12 ? (nper * 12 + 31) / 32 * 4
                     : depth == 16 ? nper * 2
                                   : nper;
    uint8_t hdr[2048];
    memset(hdr, 0, sizeof hdr);
    memset(hdr + 1664, 0xFF, 384); // undefined fields of the film and TV headers (all ones)
    put_str(hdr, 4, "XPDS");       // little endian, like Blender's
    le32(hdr + 4, 2048);           // image offset
    put_str(hdr + 8, 8, "V2.0");
    le32(hdr + 16, (uint32_t)(2048 + row_bytes * h)); // file size
    le32(hdr + 20, 1);                                 // ditto key: new frame
    le32(hdr + 24, 1664);                              // generic header size
    le32(hdr + 28, 384);                               // industry header size
    put_str(hdr + 36, 100, "render.dpx");
    put_str(hdr + 160, 100, "Tlender");
    le32(hdr + 660, 0xFFFFFFFF); // encryption key: none
    le16(hdr + 768, 0);          // orientation: left to right, top to bottom
    le16(hdr + 770, 1);          // one element
    le32(hdr + 772, (uint32_t)w);
    le32(hdr + 776, (uint32_t)h);
    uint8_t* el = hdr + 780; // image element 1
    le32(el + 0, 0);         // unsigned
    le32(el + 4, 0);         // reference low data / quantity
    lef(el + 8, 0.0f);
    le32(el + 12, (uint32_t)((1 << depth) - 1));
    lef(el + 16, o->cineon_log ? 2.048f : (float)((1 << depth) - 1));
    el[20] = (uint8_t)(comps == 1 ? 6 : comps == 3 ? 50 : 51); // descriptor: luma, RGB, RGBA
    el[21] = (uint8_t)(o->cineon_log ? 1 : 2);                 // transfer: printing density / linear
    el[22] = (uint8_t)(o->cineon_log ? 1 : 2);                 // colorimetric
    el[23] = (uint8_t)depth;
    le16(el + 24, depth == 10 ? 1 : 0); // packing
    le16(el + 26, 0);                   // no encoding
    le32(el + 28, 2048);                // data offset
    if (o->cineon_log) { // the TV header's gamma / black / white (Blender's logImage reads them)
        lef(hdr + 1920 + 28, o->cineon_gamma > 0.0f ? o->cineon_gamma : 1.7f);
        lef(hdr + 1920 + 32, (float)(o->cineon_black > 0 ? o->cineon_black : 95));
        lef(hdr + 1920 + 44, (float)(o->cineon_white > 0 ? o->cineon_white : 685));
    }
    ob_put(b, hdr, sizeof hdr);
    for (int y = 0; y < h; y++) dpx_row(b, s + (size_t)y * nper, nper, depth);
    free(s);
    return true;
}

static bool write_cineon(OBuf* b, const OutImage* im, const OutputSettings* o) {
    float* s = imo_samples(im, 3, true);
    if (!s) return false;
    int w = im->w, h = im->h;
    uint8_t hdr[1024];
    memset(hdr, 0, sizeof hdr);
    be32(hdr, 0x802A5FD7); // magic (big endian)
    be32(hdr + 4, 1024);   // image offset
    be32(hdr + 8, 1024);   // generic header
    be32(hdr + 12, 0);     // industry header
    be32(hdr + 16, 0);     // user data
    size_t row_bytes = ((size_t)w * 3 + 2) / 3 * 4;
    be32(hdr + 20, (uint32_t)(1024 + row_bytes * h));
    put_str(hdr + 24, 8, "V4.5");
    put_str(hdr + 32, 100, "render.cin");
    hdr[192] = 0; // orientation
    hdr[193] = 3; // channels
    for (int c = 0; c < 3; c++) {
        uint8_t* ch = hdr + 196 + c * 28;
        ch[0] = 0;                // designator: universal metric
        ch[1] = (uint8_t)(c + 1); // red, green, blue
        ch[2] = 10;               // bits
        be32(ch + 4, (uint32_t)w);
        be32(ch + 8, (uint32_t)h);
        bef(ch + 12, 0.0f);    // min data
        bef(ch + 16, 0.0f);    // min quantity
        bef(ch + 20, 1023.0f); // max data
        bef(ch + 24, 2.048f);  // max quantity (density)
    }
    hdr[680] = 0; // interleave: pixel
    hdr[681] = 5; // packing: 32-bit words, left justified
    ob_put(b, hdr, sizeof hdr);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w * 3; x += 3) {
            uint32_t word = 0;
            for (int k = 0; k < 3; k++)
                word |= (uint32_t)qn(cineon_code(s[(size_t)y * w * 3 + x + k], o), 1023) << (22 - 10 * k);
            ob_u32be(b, word);
        }
    free(s);
    return true;
}

// --- Dispatch ------------------------------------------------------------------------------------------------------
static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

bool image_write(const char* path, const OutImage* im, const OutputSettings* o, char* err, size_t err_cap) {
    if (!im || im->w <= 0 || im->h <= 0 || !im->linear || !im->display) {
        set_err(err, err_cap, N_("Imagem vazia"));
        return false;
    }
    OutputSettings s = *o;
    output_settings_validate(&s);
    OBuf b = { 0 };
    bool ok = false;
    switch (s.file_format) {
    case IMF_PNG: ok = write_png(&b, im, &s); break;
    case IMF_JPEG: ok = write_jpeg(&b, im, &s); break;
    case IMF_BMP: ok = write_bmp(&b, im, &s); break;
    case IMF_TARGA: ok = write_tga(&b, im, &s, true); break;
    case IMF_TARGA_RAW: ok = write_tga(&b, im, &s, false); break;
    case IMF_TIFF: ok = write_tiff(&b, im, &s); break;
    case IMF_OPEN_EXR: ok = imo_exr(&b, im, &s, false, err, err_cap); break;
    case IMF_OPEN_EXR_MULTILAYER: ok = imo_exr(&b, im, &s, true, err, err_cap); break;
    case IMF_HDR: ok = write_hdr(&b, im, &s); break;
    case IMF_IRIS: ok = write_iris(&b, im, &s); break;
    case IMF_CINEON: ok = write_cineon(&b, im, &s); break;
    case IMF_DPX: ok = write_dpx(&b, im, &s); break;
    case IMF_JPEG2000: ok = imo_jp2(&b, im, &s, err, err_cap); break;
    case IMF_WEBP: ok = imo_webp(&b, im, &s, err, err_cap); break;
    default: set_err(err, err_cap, N_("Formato de vídeo: use a renderização da animação")); break;
    }
    if (!ok || b.fail) {
        if (ok || !err || !err[0]) set_err(err, err_cap, N_("Memória insuficiente para salvar a imagem"));
        free(b.p);
        return false;
    }
    char tmp[TL_OUTPUT_PATH_LEN * 2 + 8];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        set_err(err, err_cap, N_("Não foi possível criar o arquivo"));
        free(b.p);
        return false;
    }
    bool wrote = fwrite(b.p, 1, b.n, f) == b.n;
    wrote = fclose(f) == 0 && wrote;
    free(b.p);
    if (!wrote || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        set_err(err, err_cap, N_("Erro ao gravar o arquivo"));
        return false;
    }
    return true;
}

void output_movie_path(const OutputSettings* o, const char* blend_dir, int start, int end, const char* ext, char* out,
                       size_t cap) {
    char path[TL_OUTPUT_PATH_LEN * 2 + 16];
    absolute_output(o->filepath, blend_dir, path, sizeof path);
    size_t pl = strlen(path), el = strlen(ext);
    if (o->use_file_extension && pl >= el && el && _strnicmp(path + pl - el, ext, el) == 0) {
        snprintf(out, cap, "%s", path); // already a movie name
        return;
    }
    const char* name = path;
    for (const char* p = path; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    char* run = NULL;
    int n = 0;
    for (char* p = (char*)name; *p; p++)
        if (*p == '#') {
            int k = 1;
            while (p[k] == '#') k++;
            run = p;
            n = k;
            p += k - 1;
        }
    char res[sizeof path + 64];
    if (run) snprintf(res, sizeof res, "%.*s%0*d-%0*d%s", (int)(run - path), path, n, start, n, end, run + n);
    else snprintf(res, sizeof res, "%s%04d-%04d", path, start, end);
    if (o->use_file_extension) {
        size_t rl = strlen(res);
        snprintf(res + rl, sizeof res - rl, "%s", ext);
    }
    snprintf(out, cap, "%s", res);
}

void output_path_with_folder(const char* filepath, const char* folder, const char* blend_dir, char* out, size_t cap) {
    if (!cap) return;
    const char* name = filepath ? filepath : "";
    for (const char* p = name; *p; p++)
        if (*p == '/' || *p == '\\') name = p + 1;
    char dir[1024];
    snprintf(dir, sizeof dir, "%s", folder ? folder : "");
    size_t n = strlen(dir);
    while (n && (dir[n - 1] == '/' || dir[n - 1] == '\\')) dir[--n] = '\0';
    // inside the .tlend's folder: relative ("//sub/")
    char base[1024];
    snprintf(base, sizeof base, "%s", blend_dir ? blend_dir : "");
    size_t bn = strlen(base);
    while (bn && (base[bn - 1] == '/' || base[bn - 1] == '\\')) base[--bn] = '\0';
    bool inside = bn > 0 && n >= bn;
    for (size_t i = 0; inside && i < bn; i++) {
        char a = dir[i], b = base[i];
        if (a == '\\') a = '/';
        if (b == '\\') b = '/';
        if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
        if (a != b) inside = false;
    }
    if (inside && n > bn && dir[bn] != '/' && dir[bn] != '\\') inside = false; // "C:\a" vs "C:\ab"
    if (inside) {
        char rel[1024];
        size_t k = 0;
        rel[k++] = '/';
        rel[k++] = '/';
        for (size_t i = bn + (n > bn ? 1 : 0); i < n && k + 2 < sizeof rel; i++) rel[k++] = dir[i] == '\\' ? '/' : dir[i];
        if (k > 2) rel[k++] = '/';
        rel[k] = '\0';
        snprintf(out, cap, "%s%s", rel, name);
    } else {
        snprintf(out, cap, "%s%s%s", dir, n ? "\\" : "", name);
    }
}

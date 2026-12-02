// Render output (2026-10-22): every image writer read back (PNG and JPEG by the program's own decoders, the others by
// the small readers below), output paths like Blender's, the AVI writer and the MP4 of Media Foundation (frame count by
// the MP4 boxes). `imageout-export <folder>` writes one file per format and option + expected.bin for
// tools/imageout_verify.py, which opens them in Blender. Included by test_core.c.
#include "imageout_internal.h"
#include "io_fbx_internal.h"
#include "videoout.h"

// The test image: odd size, a hue ramp across, brightness down the rows, some HDR and negative values.
typedef struct ImoTest {
    int w, h;
    float *lin, *disp, *alpha;
} ImoTest;

static void imo_test_make(ImoTest* t, int w, int h) {
    t->w = w;
    t->h = h;
    t->lin = malloc((size_t)w * h * 12);
    t->disp = malloc((size_t)w * h * 12);
    t->alpha = malloc((size_t)w * h * 4);
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            float* c = t->lin + ((size_t)y * w + x) * 3;
            float hue = (float)x / (w - 1) * 6.0f, v = powf(2.0f, 3.0f - 12.0f * (float)y / (h - 1));
            float r = fabsf(hue - 3.0f) - 1.0f, g = 2.0f - fabsf(hue - 2.0f), b = 2.0f - fabsf(hue - 4.0f);
            c[0] = v * (r < 0 ? 0 : r > 1 ? 1 : r);
            c[1] = v * (g < 0 ? 0 : g > 1 ? 1 : g);
            c[2] = v * (b < 0 ? 0 : b > 1 ? 1 : b);
            if (x == 3 && y == 4) c[1] = -0.25f; // a negative value survives in float formats
            t->alpha[(size_t)y * w + x] = 1.0f;
        }
    ColorView v = { VIEW_STANDARD, LOOK_NONE, 0.0f, 1.0f };
    cm_display_image_f(&v, t->lin, w, h, t->disp);
}

static void imo_test_free(ImoTest* t) {
    free(t->lin);
    free(t->disp);
    free(t->alpha);
}

static uint8_t* imo_read(const char* path, size_t* len) { return cm_read_file(path, len); }

static float imo_sample(const ImoTest* t, int x, int y, int c, int comps, bool linear) {
    const float* s = (linear ? t->lin : t->disp) + ((size_t)y * t->w + x) * 3;
    if (comps == 1) return 0.2126f * s[0] + 0.7152f * s[1] + 0.0722f * s[2];
    return c < 3 ? s[c] : 1.0f;
}

static uint16_t rd16le(const uint8_t* p) { return (uint16_t)(p[0] | p[1] << 8); }
static uint32_t rd32le(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t rd32be(const uint8_t* p) { return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

static float imo_half(uint16_t h) {
    uint32_t s = (h >> 15) & 1, e = (h >> 10) & 31, m = h & 1023, u;
    if (e == 0) {
        float f = ldexpf((float)m, -24);
        return s ? -f : f;
    }
    if (e == 31) u = s << 31 | 0x7F800000 | m << 13;
    else u = s << 31 | (e - 15 + 127) << 23 | m << 13;
    float f;
    memcpy(&f, &u, 4);
    return f;
}

// --- Small readers (the subsets the writers produce) -> float samples, top row first --------------------------------
typedef struct ImoRead {
    int w, h, comps;
    float* s;
} ImoRead;

static bool rd_bmp(const uint8_t* d, size_t n, ImoRead* r) {
    if (n < 54 || d[0] != 'B' || d[1] != 'M') return false;
    uint32_t off = rd32le(d + 10);
    r->w = (int)rd32le(d + 18);
    r->h = (int)rd32le(d + 22);
    int bpp = rd16le(d + 28);
    r->comps = bpp == 8 ? 1 : 3;
    size_t row = ((size_t)r->w * (bpp / 8) + 3) & ~(size_t)3;
    if (off + row * r->h > n) return false;
    r->s = malloc((size_t)r->w * r->h * r->comps * 4);
    for (int y = 0; y < r->h; y++) {
        const uint8_t* src = d + off + row * (r->h - 1 - y);
        for (int x = 0; x < r->w; x++)
            for (int c = 0; c < r->comps; c++)
                r->s[((size_t)y * r->w + x) * r->comps + c] = src[x * r->comps + (r->comps == 3 ? 2 - c : 0)] / 255.0f;
    }
    return true;
}

static bool rd_tga(const uint8_t* d, size_t n, ImoRead* r) {
    if (n < 18) return false;
    int type = d[2];
    r->w = rd16le(d + 12);
    r->h = rd16le(d + 14);
    int bpp = d[16];
    r->comps = bpp / 8;
    bool rle = type >= 9;
    size_t np = (size_t)r->w * r->h, p = 18;
    uint8_t* px = malloc(np * r->comps);
    size_t i = 0;
    while (i < np && p < n) {
        if (!rle) {
            memcpy(px + i * r->comps, d + p, r->comps);
            p += r->comps;
            i++;
            continue;
        }
        int hdr = d[p++], cnt = (hdr & 127) + 1;
        for (int k = 0; k < cnt && i < np; k++, i++) {
            memcpy(px + i * r->comps, d + p, r->comps);
            if (!(hdr & 128)) p += r->comps;
        }
        if (hdr & 128) p += r->comps;
    }
    r->s = malloc(np * r->comps * 4);
    for (int y = 0; y < r->h; y++) // origin bottom left
        for (int x = 0; x < r->w; x++) {
            const uint8_t* c = px + ((size_t)(r->h - 1 - y) * r->w + x) * r->comps;
            float* o = r->s + ((size_t)y * r->w + x) * r->comps;
            if (r->comps == 1) o[0] = c[0] / 255.0f;
            else {
                o[0] = c[2] / 255.0f;
                o[1] = c[1] / 255.0f;
                o[2] = c[0] / 255.0f;
                if (r->comps == 4) o[3] = c[3] / 255.0f;
            }
        }
    free(px);
    return i == np;
}

static size_t lzw_decode(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    uint16_t prefix[4096];
    uint8_t suffix[4096], first[4096], stack[4096];
    int next = 258, width = 9, old = -1;
    uint32_t buf = 0;
    int cnt = 0;
    size_t o = 0, ip = 0;
    for (;;) {
        while (cnt < width && ip < n) {
            buf = buf << 8 | in[ip++];
            cnt += 8;
        }
        if (cnt < width) break;
        int code = (int)(buf >> (cnt - width)) & ((1 << width) - 1);
        cnt -= width;
        if (code == 257) break;
        if (code == 256) {
            next = 258;
            width = 9;
            old = -1;
            continue;
        }
        int cur = code, sp = 0;
        if (code > next) break; // corrupt
        if (code >= next) { // KwKwK
            if (old < 0) break;
            stack[sp++] = first[old];
            cur = old;
        }
        while (cur >= 258 && sp < 4095) {
            stack[sp++] = suffix[cur];
            cur = prefix[cur];
        }
        stack[sp++] = (uint8_t)cur;
        uint8_t f = (uint8_t)cur;
        while (sp && o < cap) out[o++] = stack[--sp];
        if (old >= 0 && next < 4096) {
            prefix[next] = (uint16_t)old;
            suffix[next] = f;
            first[next] = old < 258 ? (uint8_t)old : first[old];
            next++;
        }
        if (code < 258) first[code] = (uint8_t)code;
        old = code;
        if (next == 511) width = 10;
        else if (next == 1023) width = 11;
        else if (next == 2047) width = 12;
    }
    return o;
}

static bool rd_tiff(const uint8_t* d, size_t n, ImoRead* r) {
    if (n < 8 || memcmp(d, "II*", 3) != 0) return false;
    const uint8_t* ifd = d + rd32le(d + 4);
    int count = rd16le(ifd);
    uint32_t w = 0, h = 0, bps = 8, comp = 1, spp = 1, rps = 0, offs = 0, lens = 0, nstrips = 0;
    for (int i = 0; i < count; i++) {
        const uint8_t* e = ifd + 2 + i * 12;
        int tag = rd16le(e), type = rd16le(e + 2);
        uint32_t cnt = rd32le(e + 4), val = type == 3 ? rd16le(e + 8) : rd32le(e + 8);
        if (tag == 256) w = val;
        else if (tag == 257) h = val;
        else if (tag == 258) bps = cnt > 2 ? rd16le(d + val) : val & 0xFFFF;
        else if (tag == 259) comp = val;
        else if (tag == 277) spp = val;
        else if (tag == 278) rps = val;
        else if (tag == 273) { offs = val; nstrips = cnt; }
        else if (tag == 279) lens = val;
    }
    r->w = (int)w;
    r->h = (int)h;
    r->comps = (int)spp;
    size_t row = (size_t)w * spp * (bps / 8);
    uint8_t* raw = malloc(row * h + 16);
    uint8_t* tmp = malloc(row * rps + 16);
    bool ok = true;
    for (uint32_t st = 0; st < nstrips && ok; st++) {
        uint32_t so = nstrips == 1 ? offs : rd32le(d + offs + st * 4), sl = nstrips == 1 ? lens : rd32le(d + lens + st * 4);
        uint32_t rows = (st + 1) * rps <= h ? rps : h - st * rps;
        size_t want = row * rows;
        uint8_t* dst = raw + row * st * rps;
        if (comp == 1) memcpy(dst, d + so, want);
        else if (comp == 8) ok = fbx_inflate(d + so, sl, dst, want);
        else if (comp == 5) ok = lzw_decode(d + so, sl, dst, want) == want;
        else if (comp == 32773) {
            size_t o = 0, p = so;
            while (o < want && p < so + sl) {
                int c = (int8_t)d[p++];
                if (c >= 0) {
                    memcpy(dst + o, d + p, (size_t)c + 1);
                    o += c + 1;
                    p += c + 1;
                } else if (c != -128) {
                    memset(dst + o, d[p++], (size_t)(1 - c));
                    o += 1 - c;
                }
            }
            ok = o == want;
        }
    }
    free(tmp);
    r->s = malloc((size_t)w * h * spp * 4);
    for (size_t i = 0; i < (size_t)w * h * spp; i++)
        r->s[i] = bps == 16 ? rd16le(raw + i * 2) / 65535.0f : raw[i] / 255.0f;
    free(raw);
    return ok;
}

static bool rd_hdr(const uint8_t* d, size_t n, ImoRead* r) {
    const char* hdr = strstr((const char*)d, "\n-Y ");
    if (!hdr || sscanf(hdr + 1, "-Y %d +X %d", &r->h, &r->w) != 2) return false;
    size_t p = (size_t)((const uint8_t*)strchr(hdr + 1, '\n') - d) + 1;
    r->comps = 3;
    r->s = malloc((size_t)r->w * r->h * 12);
    uint8_t* line = malloc((size_t)r->w * 4);
    for (int y = 0; y < r->h; y++) {
        if (r->w >= 8 && d[p] == 2 && d[p + 1] == 2) {
            p += 4;
            for (int c = 0; c < 4; c++)
                for (int x = 0; x < r->w && p < n;) {
                    int cnt = d[p++];
                    if (cnt > 128) {
                        cnt -= 128;
                        for (int k = 0; k < cnt; k++) line[(x + k) * 4 + c] = d[p];
                        p++;
                    } else {
                        for (int k = 0; k < cnt; k++) line[(x + k) * 4 + c] = d[p++];
                    }
                    x += cnt;
                }
        } else {
            memcpy(line, d + p, (size_t)r->w * 4);
            p += (size_t)r->w * 4;
        }
        for (int x = 0; x < r->w; x++) {
            const uint8_t* e = line + x * 4;
            float f = e[3] ? ldexpf(1.0f, e[3] - 136) : 0.0f;
            for (int c = 0; c < 3; c++) r->s[((size_t)y * r->w + x) * 3 + c] = e[3] ? (e[c] + 0.5f) * f : 0.0f;
        }
    }
    free(line);
    return true;
}

static void exr_unpredict(uint8_t* t, size_t n, uint8_t* out) {
    for (size_t i = 1; i < n; i++) t[i] = (uint8_t)(t[i - 1] + t[i] - 128);
    const uint8_t* t1 = t;
    const uint8_t* t2 = t + (n + 1) / 2;
    for (size_t i = 0; i < n; i += 2) {
        out[i] = *t1++;
        if (i + 1 < n) out[i + 1] = *t2++;
    }
}

// EXR: channels sorted by name; returns R G B (A) or Y in that order of comps
static bool rd_exr(const uint8_t* d, size_t n, ImoRead* r, int* codec_out) {
    if (n < 8 || rd32le(d) != 20000630) return false;
    size_t p = 8;
    char names[8][96];
    int types[8], nch = 0, codec = 0, x1 = 0, y1 = 0;
    while (p < n && d[p]) {
        const char* name = (const char*)d + p;
        p += strlen(name) + 1;
        const char* type = (const char*)d + p;
        p += strlen(type) + 1;
        uint32_t size = rd32le(d + p);
        p += 4;
        if (!strcmp(name, "channels")) {
            size_t q = p;
            while (d[q] && nch < 8) {
                snprintf(names[nch], 96, "%s", (const char*)d + q);
                q += strlen((const char*)d + q) + 1;
                types[nch++] = (int)rd32le(d + q);
                q += 16;
            }
        } else if (!strcmp(name, "compression")) codec = d[p];
        else if (!strcmp(name, "dataWindow")) {
            x1 = (int)rd32le(d + p + 8);
            y1 = (int)rd32le(d + p + 12);
        }
        p += size;
    }
    p++;
    *codec_out = codec;
    r->w = x1 + 1;
    r->h = y1 + 1;
    static const int LINES[5] = { 1, 1, 1, 16, 32 };
    if (codec > 3) return false; // PIZ: Blender checks it
    int lines = LINES[codec];
    int chunks = (r->h + lines - 1) / lines;
    r->comps = nch;
    r->s = malloc((size_t)r->w * r->h * nch * 4);
    int bpp_total = 0;
    for (int k = 0; k < nch; k++) bpp_total += types[k] == 1 ? 2 : 4;
    size_t block = (size_t)r->w * bpp_total * lines;
    uint8_t* raw = malloc(block);
    uint8_t* tmp = malloc(block);
    // file channel k -> output component: R G B A order (single Y stays 0)
    int dst[8];
    for (int k = 0; k < nch; k++) {
        const char* last = strrchr(names[k], '.');
        char c = last ? last[1] : names[k][0];
        dst[k] = c == 'R' ? 0 : c == 'G' ? 1 : c == 'B' ? 2 : c == 'A' ? 3 : 0;
    }
    bool ok = true;
    for (int ch = 0; ch < chunks && ok; ch++) {
        uint64_t off = rd32le(d + p + ch * 8) | (uint64_t)rd32le(d + p + ch * 8 + 4) << 32;
        int y0 = (int)rd32le(d + off);
        uint32_t len = rd32le(d + off + 4);
        const uint8_t* data = d + off + 8;
        int rows = y0 + lines <= r->h ? lines : r->h - y0;
        size_t want = (size_t)r->w * bpp_total * rows;
        if (len == want) memcpy(raw, data, want);
        else if (codec == 1) {
            size_t o = 0, q = 0;
            while (o < want && q < len) {
                int c = (int8_t)data[q++];
                if (c < 0) {
                    memcpy(tmp + o, data + q, (size_t)-c);
                    o += -c;
                    q += -c;
                } else {
                    memset(tmp + o, data[q++], (size_t)c + 1);
                    o += c + 1;
                }
            }
            exr_unpredict(tmp, want, raw);
        } else if (codec == 2 || codec == 3) {
            ok = fbx_inflate(data, len, tmp, want);
            exr_unpredict(tmp, want, raw);
        }
        size_t q = 0;
        for (int y = y0; y < y0 + rows; y++)
            for (int k = 0; k < nch; k++)
                for (int x = 0; x < r->w; x++) {
                    float v;
                    if (types[k] == 1) {
                        v = imo_half(rd16le(raw + q));
                        q += 2;
                    } else {
                        uint32_t u = rd32le(raw + q);
                        memcpy(&v, &u, 4);
                        q += 4;
                    }
                    int c = nch == 1 ? 0 : dst[k];
                    r->s[((size_t)y * r->w + x) * nch + c] = v;
                }
    }
    free(raw);
    free(tmp);
    return ok;
}

static bool rd_iris(const uint8_t* d, size_t n, ImoRead* r) {
    if (n < 512 || d[0] != 1 || d[1] != 0xDA) return false;
    r->w = d[6] << 8 | d[7];
    r->h = d[8] << 8 | d[9];
    r->comps = d[11];
    r->s = malloc((size_t)r->w * r->h * r->comps * 4);
    size_t tables = (size_t)r->h * r->comps;
    for (int c = 0; c < r->comps; c++)
        for (int y = 0; y < r->h; y++) {
            uint32_t at = rd32be(d + 512 + ((size_t)c * r->h + y) * 4);
            int x = 0;
            while (at < n && x < r->w) {
                int b = d[at++], cnt = b & 127;
                if (!cnt) break;
                for (int k = 0; k < cnt && x < r->w; k++, x++)
                    r->s[((size_t)(r->h - 1 - y) * r->w + x) * r->comps + c] = (b & 128 ? d[at + k] : d[at]) / 255.0f;
                at += b & 128 ? cnt : 1;
            }
        }
    (void)tables;
    return true;
}

static bool rd_dpx(const uint8_t* d, size_t n, ImoRead* r) {
    if (n < 2048 || memcmp(d, "XPDS", 4) != 0) return false; // little endian (Blender's)
    r->w = (int)rd32le(d + 772);
    r->h = (int)rd32le(d + 776);
    int desc = d[780 + 20], depth = d[780 + 23];
    r->comps = desc == 6 ? 1 : desc == 50 ? 3 : 4;
    r->s = malloc((size_t)r->w * r->h * r->comps * 4);
    size_t p = rd32le(d + 4), nper = (size_t)r->w * r->comps, maxv = (1u << depth) - 1;
    for (int y = 0; y < r->h; y++) {
        float* o = r->s + (size_t)y * nper;
        if (depth == 10) {
            for (size_t i = 0; i < nper; i += 3) {
                uint32_t wd = rd32le(d + p);
                p += 4;
                for (int k = 0; k < 3 && i + k < nper; k++) o[i + k] = ((wd >> (22 - 10 * k)) & 1023) / 1023.0f;
            }
        } else if (depth == 8) {
            for (size_t i = 0; i < nper; i++) o[i] = d[p + i] / 255.0f;
            p += nper; // rows not padded
        } else if (depth == 12) { // packed LSB first across 32-bit words
            uint64_t acc = 0;
            int bits = 0;
            for (size_t i = 0; i < nper; i++) {
                if (bits < 12) {
                    acc |= (uint64_t)rd32le(d + p) << bits;
                    p += 4;
                    bits += 32;
                }
                o[i] = (float)(acc & 4095) / 4095.0f;
                acc >>= 12;
                bits -= 12;
            }
        } else {
            for (size_t i = 0; i < nper; i++) o[i] = rd16le(d + p + i * 2) / (float)maxv;
            p += nper * 2;
        }
    }
    return true;
}

// The worst difference between what was read and the test image: mode 0 display values, 1 scene linear (relative),
// 2 scene linear clamped to 0..1 (DPX).
static double imo_compare(const ImoTest* t, const ImoRead* r, int mode, double* worst_abs) {
    double worst = 0;
    for (int y = 0; y < t->h; y++)
        for (int x = 0; x < t->w; x++)
            for (int c = 0; c < r->comps; c++) {
                float want = imo_sample(t, x, y, c, r->comps, mode != 0);
                if (mode != 1) want = want < 0 ? 0 : want > 1 ? 1 : want;
                double diff = fabs(r->s[((size_t)y * t->w + x) * r->comps + c] - want);
                if (mode == 1) diff /= fmax(fabs(want), 1e-3);
                if (diff > worst) worst = diff;
            }
    *worst_abs = worst;
    return worst;
}

static void test_imageout_formats(void) {
    printf("\n[saída: cada formato relido]\n");
    ImoTest t;
    imo_test_make(&t, 67, 45);
    OutImage im = { t.w, t.h, t.lin, t.disp, t.alpha, "ViewLayer" };
    char path[256];
    struct {
        int fmt, mode, depth, opt;
        const char* ext;
        double tol; // display: levels of 1/255 (8-bit) or relative (float)
    } cases[] = {
        { IMF_PNG, IMC_RGBA, 8, 15, "png", 0.5 / 255 },     { IMF_PNG, IMC_RGB, 16, 90, "png", 0.5 / 255 + 1e-6 },
        { IMF_PNG, IMC_BW, 8, 0, "png", 0.5 / 255 },        { IMF_BMP, IMC_RGB, 8, 0, "bmp", 0.5 / 255 },
        { IMF_BMP, IMC_BW, 8, 0, "bmp", 0.5 / 255 },        { IMF_TARGA, IMC_RGBA, 8, 0, "tga", 0.5 / 255 },
        { IMF_TARGA_RAW, IMC_RGB, 8, 0, "tga", 0.5 / 255 }, { IMF_TARGA, IMC_BW, 8, 0, "tga", 0.5 / 255 },
        { IMF_TIFF, IMC_RGB, 8, TIFF_NONE, "tif", 0.5 / 255 }, { IMF_TIFF, IMC_RGBA, 16, TIFF_DEFLATE, "tif", 0.5 / 65535 },
        { IMF_TIFF, IMC_RGB, 8, TIFF_LZW, "tif", 0.5 / 255 }, { IMF_TIFF, IMC_BW, 16, TIFF_LZW, "tif", 0.5 / 65535 },
        { IMF_TIFF, IMC_RGBA, 8, TIFF_PACKBITS, "tif", 0.5 / 255 }, { IMF_IRIS, IMC_RGBA, 8, 0, "rgb", 0.5 / 255 },
        { IMF_IRIS, IMC_BW, 8, 0, "rgb", 0.5 / 255 },       { IMF_DPX, IMC_RGB, 10, 0, "dpx", 0.5 / 1023 },
        { IMF_DPX, IMC_RGBA, 8, 0, "dpx", 0.5 / 255 },      { IMF_DPX, IMC_RGB, 12, 0, "dpx", 0.5 / 4095 },
        { IMF_DPX, IMC_BW, 16, 0, "dpx", 0.5 / 65535 },
    };
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = cases[i].fmt;
        o.color_mode = cases[i].mode;
        o.color_depth = cases[i].depth;
        o.compression = cases[i].opt;
        o.tiff_codec = cases[i].opt;
        snprintf(path, sizeof path, "tlender_test_out_%d.%s", (int)i, cases[i].ext);
        char err[160] = "";
        bool ok = image_write(path, &im, &o, err, sizeof err);
        size_t n = 0;
        uint8_t* d = ok ? imo_read(path, &n) : NULL;
        ImoRead r = { 0 };
        bool read = false;
        if (d) {
            switch (cases[i].fmt) {
            case IMF_PNG: {
                int w, h;
                char e2[64];
                uint8_t* px = png_decode_rgba(d, n, &w, &h, e2, sizeof e2);
                if (px) { // 8-bit RGBA (16-bit rounded): compare as 8 bits
                    r.w = w;
                    r.h = h;
                    r.comps = imo_comps(cases[i].mode);
                    r.s = malloc((size_t)w * h * r.comps * 4);
                    for (int k = 0; k < w * h; k++)
                        for (int c = 0; c < r.comps; c++) r.s[k * r.comps + c] = px[k * 4 + c] / 255.0f;
                    free(px);
                    read = true;
                    cases[i].tol = 0.5 / 255 + 1e-6;
                }
                break;
            }
            case IMF_BMP: read = rd_bmp(d, n, &r); break;
            case IMF_TARGA:
            case IMF_TARGA_RAW: read = rd_tga(d, n, &r); break;
            case IMF_TIFF: read = rd_tiff(d, n, &r); break;
            case IMF_IRIS: read = rd_iris(d, n, &r); break;
            case IMF_DPX: read = rd_dpx(d, n, &r); break;
            }
        }
        double worst = 1e9;
        if (read && r.w == t.w && r.h == t.h && r.comps == imo_comps(cases[i].mode)) imo_compare(&t, &r, cases[i].fmt == IMF_DPX ? 2 : 0, &worst);
        CHECK(ok && read && worst <= cases[i].tol + 1e-7, "%-5s %-4s %2d bits (opção %d): relido, diferença %.2g (%zu bytes) %s",
              imf_blender_id(cases[i].fmt), cases[i].mode == IMC_BW ? "BW" : cases[i].mode == IMC_RGB ? "RGB" : "RGBA",
              cases[i].depth, cases[i].opt, worst, n, err);
        free(r.s);
        free(d);
        tl_remove_file(path);
    }
    // float formats: the scene-linear values (half: 2^-11 relative; RGBE: 1/128 relative to the largest channel)
    for (int codec = 0; codec < EXR_CODEC_COUNT; codec++)
        for (int depth = 16; depth <= 32; depth += 16)
            for (int ml = 0; ml < 2; ml++) {
                OutputSettings o;
                output_settings_default(&o);
                o.file_format = ml ? IMF_OPEN_EXR_MULTILAYER : IMF_OPEN_EXR;
                o.color_mode = codec == EXR_ZIPS ? IMC_BW : IMC_RGBA;
                o.color_depth = depth;
                o.exr_codec = codec;
                snprintf(path, sizeof path, "tlender_test_out_exr.exr");
                char err[160] = "";
                bool ok = image_write(path, &im, &o, err, sizeof err);
                size_t n = 0;
                uint8_t* d = ok ? imo_read(path, &n) : NULL;
                ImoRead r = { 0 };
                int file_codec = -1;
                bool read = d && rd_exr(d, n, &r, &file_codec);
                double worst = 1e9;
                if (codec == EXR_PIZ) { // our reader stops at PIZ: the header and the codec (Blender reads the data)
                    CHECK(ok && d && file_codec == EXR_PIZ, "EXR PIZ %s %d bits: gravado (%zu bytes) %s",
                          ml ? "multilayer" : "", depth, n, err);
                } else {
                    if (read && r.w == t.w && r.h == t.h) imo_compare(&t, &r, 1, &worst);
                    CHECK(ok && read && file_codec == codec && worst < (depth == 16 ? 1e-3 : 1e-6),
                          "EXR %s codec %d %d bits %s: relido, erro relativo %.2g (%zu bytes)", ml ? "multilayer" : "",
                          codec, depth, o.color_mode == IMC_BW ? "BW" : "RGBA", worst, n);
                }
                free(r.s);
                free(d);
            }
    tl_remove_file(path);
    {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_HDR;
        snprintf(path, sizeof path, "tlender_test_out.hdr");
        char err[160] = "";
        bool ok = image_write(path, &im, &o, err, sizeof err);
        size_t n = 0;
        uint8_t* d = ok ? imo_read(path, &n) : NULL;
        ImoRead r = { 0 };
        bool read = d && rd_hdr(d, n, &r);
        // RGBE: each channel within 1/256 of the largest one
        double worst = 0;
        for (int i = 0; read && i < t.w * t.h; i++) {
            const float* c = t.lin + i * 3;
            float mx = fmaxf(c[0], fmaxf(c[1], c[2]));
            for (int k = 0; k < 3; k++) {
                double want = c[k] > 0 ? c[k] : 0;
                double e = mx > 0 ? fabs(r.s[i * 3 + k] - want) / mx : fabs(r.s[i * 3 + k]);
                if (e > worst) worst = e;
            }
        }
        CHECK(ok && read && r.w == t.w && r.h == t.h && worst < 1.0 / 128, "Radiance HDR: relido, erro %.4f do canal maior",
              worst);
        free(r.s);
        free(d);
        tl_remove_file(path);
    }
    { // JPEG 2000 and WebP: the boxes / chunks and markers (Blender decodes them: tools/imageout_verify.py)
        OutputSettings o;
        output_settings_default(&o);
        for (int k = 0; k < 3; k++) {
            o.file_format = k < 2 ? IMF_JPEG2000 : IMF_WEBP;
            o.jpeg2k_codec = k == 1 ? JP2_J2K : JP2_JP2;
            o.color_mode = k == 1 ? IMC_RGB : IMC_RGBA;
            o.color_depth = k == 1 ? 16 : 8;
            o.quality = 100;
            snprintf(path, sizeof path, "tlender_test_out_%d%s", k, imf_extension(o.file_format, &o));
            char err[160] = "";
            bool ok = image_write(path, &im, &o, err, sizeof err);
            size_t n = 0;
            uint8_t* d = ok ? imo_read(path, &n) : NULL;
            bool good = false;
            if (d && k == 0) good = n > 40 && !memcmp(d + 4, "jP  ", 4) && !memcmp(d + 16, "ftyp", 4) && d[n - 2] == 0xFF &&
                                    d[n - 1] == 0xD9;
            if (d && k == 1) good = n > 4 && d[0] == 0xFF && d[1] == 0x4F && d[n - 2] == 0xFF && d[n - 1] == 0xD9;
            if (d && k == 2) good = n > 30 && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "WEBPVP8L", 8) && d[20] == 0x2F &&
                                    rd32le(d + 4) == n - 8;
            CHECK(ok && good, "%s: estrutura do arquivo (%zu bytes) %s", k == 0 ? "JP2" : k == 1 ? "J2K 16 bits" : "WebP", n, err);
            free(d);
            tl_remove_file(path);
        }
    }
    { // JPEG through the program's own decoder: PSNR at quality 90
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_JPEG;
        o.color_mode = IMC_RGB;
        for (int q = 0; q < 2; q++) {
            o.quality = q ? 95 : 75;
            snprintf(path, sizeof path, "tlender_test_out.jpg");
            char err[160] = "";
            bool ok = image_write(path, &im, &o, err, sizeof err);
            int w = 0, h = 0;
            char e2[64] = "";
            size_t n = 0;
            uint8_t* d = ok ? imo_read(path, &n) : NULL;
            uint8_t* px = d ? jpeg_decode_rgba(d, n, &w, &h, e2, sizeof e2) : NULL;
            double se = 0;
            for (int i = 0; px && i < w * h; i++)
                for (int c = 0; c < 3; c++) {
                    double v = t.disp[i * 3 + c] < 0 ? 0 : t.disp[i * 3 + c] > 1 ? 255 : t.disp[i * 3 + c] * 255.0;
                    se += (px[i * 4 + c] - v) * (px[i * 4 + c] - v);
                }
            double psnr = px ? 10 * log10(255.0 * 255.0 / (se / (w * h * 3.0) + 1e-9)) : 0;
            CHECK(px && w == t.w && h == t.h && psnr > (q ? 32.0 : 30.0), "JPEG qualidade %d: %.1f dB (%zu bytes) %s",
                  o.quality, psnr, n, e2);
            free(px);
            free(d);
        }
        tl_remove_file(path);
    }
    imo_test_free(&t);
}

static void test_imageout_paths(void) {
    printf("\n[saída: caminhos como o Blender]\n");
    OutputSettings o;
    output_settings_default(&o);
    char p[512];
    output_frame_path(&o, "C:/proj", 7, p, sizeof p);
    CHECK(strcmp(p, "C:/proj/render/0007.png") == 0, "//render/ + quadro 7 = %s", p);
    snprintf(o.filepath, sizeof o.filepath, "//shots/cena_##_v2_###");
    o.file_format = IMF_OPEN_EXR;
    output_frame_path(&o, "C:\\proj\\", 12, p, sizeof p);
    CHECK(strcmp(p, "C:\\proj\\shots/cena_##_v2_012.exr") == 0, "a última sequência de # vira o quadro: %s", p);
    o.use_file_extension = false;
    snprintf(o.filepath, sizeof o.filepath, "D:/out/frame_.jpg");
    o.file_format = IMF_JPEG;
    output_frame_path(&o, NULL, 1, p, sizeof p);
    CHECK(strcmp(p, "D:/out/frame_.jpg0001") == 0, "sem extensão automática: %s", p);
    o.use_file_extension = true;
    snprintf(o.filepath, sizeof o.filepath, "//render/");
    output_movie_path(&o, "C:/proj", 1, 250, ".mp4", p, sizeof p);
    CHECK(strcmp(p, "C:/proj/render/0001-0250.mp4") == 0, "vídeo: %s", p);
    snprintf(o.filepath, sizeof o.filepath, "//anim_###.mkv");
    output_movie_path(&o, "C:/proj", 5, 20, ".mkv", p, sizeof p);
    CHECK(strcmp(p, "C:/proj/anim_###.mkv") == 0, "vídeo com o nome já com extensão fica igual: %s", p);
    snprintf(o.filepath, sizeof o.filepath, "//anim_###");
    output_movie_path(&o, "C:/proj", 5, 20, ".mkv", p, sizeof p);
    CHECK(strcmp(p, "C:/proj/anim_005-020.mkv") == 0, "vídeo com #: %s", p);
    // settings validation per format
    o.file_format = IMF_JPEG;
    o.color_mode = IMC_RGBA;
    o.color_depth = 16;
    output_settings_validate(&o);
    CHECK(o.color_mode == IMC_RGB && o.color_depth == 8, "JPEG sem alfa e só 8 bits");
    o.file_format = IMF_OPEN_EXR;
    o.color_depth = 8;
    output_settings_validate(&o);
    CHECK(o.color_depth == 16, "EXR: meia precisão por padrão");
    CHECK(imf_from_blender_id("OPEN_EXR_MULTILAYER") == IMF_OPEN_EXR_MULTILAYER && imf_from_blender_id("AVIF") == -1,
          "identificadores do Blender");
}

// The frames of an MP4 (stsz sample count of the video track) and its timescale/duration (mvhd).
static int mp4_frames(const uint8_t* d, size_t n, double* seconds) {
    int frames = -1;
    for (size_t i = 4; i + 16 < n; i++) {
        if (!memcmp(d + i, "stsz", 4) && frames < 0) frames = (int)rd32be(d + i + 12);
        if (!memcmp(d + i, "mvhd", 4) && seconds) {
            int ver = d[i + 4];
            uint32_t ts = rd32be(d + i + (ver ? 24 : 16));
            uint64_t dur = ver ? ((uint64_t)rd32be(d + i + 28) << 32 | rd32be(d + i + 32)) : rd32be(d + i + 20);
            *seconds = ts ? (double)dur / ts : 0;
        }
    }
    return frames;
}

static void test_imageout_video(void) {
    printf("\n[saída: vídeo]\n");
    int w = 161, h = 91, nf = 30; // odd sizes: padded for 4:2:0
    uint8_t* rgba = malloc((size_t)w * h * 4);
    struct {
        int container, codec;
        const char* path;
    } cases[] = {
        { VID_AVI, VCODEC_MJPEG, "tlender_test_video_mjpeg.avi" },
        { VID_AVI, VCODEC_PNG, "tlender_test_video_png.avi" },
        { VID_AVI, VCODEC_RAW, "tlender_test_video_raw.avi" },
        { VID_MPEG4, VCODEC_H264, "tlender_test_video_h264.mp4" },
    };
    for (size_t c = 0; c < sizeof cases / sizeof cases[0]; c++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_FFMPEG;
        o.video_container = cases[c].container;
        o.video_codec = cases[c].codec;
        char err[192] = "";
        double t0 = tl_time_seconds();
        VideoWriter* v = video_open(cases[c].path, &o, w, h, 24.0, err, sizeof err);
        bool ok = v != NULL;
        for (int f = 0; f < nf && ok; f++) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    uint8_t* p = rgba + ((size_t)y * w + x) * 4;
                    p[0] = (uint8_t)((x * 255) / w);
                    p[1] = (uint8_t)((y * 255) / h);
                    p[2] = (uint8_t)(f * 8);
                    p[3] = 255;
                }
            ok = video_write_frame(v, rgba, err, sizeof err);
        }
        ok = video_close(v, err, sizeof err) && ok;
        double dt = tl_time_seconds() - t0;
        size_t n = 0;
        uint8_t* d = ok ? imo_read(cases[c].path, &n) : NULL;
        if (cases[c].container == VID_AVI) {
            uint32_t frames = d && n > 64 ? rd32le(d + 48) : 0; // avih dwTotalFrames
            CHECK(ok && d && !memcmp(d, "RIFF", 4) && !memcmp(d + 8, "AVI ", 4) && frames == (uint32_t)nf,
                  "AVI %s: %u quadros, %zu bytes, %.0f ms %s", video_codec_id(cases[c].codec), frames, n, dt * 1000, err);
            if (d && cases[c].codec == VCODEC_MJPEG) { // the first frame decodes as a JPEG of the frame size
                const uint8_t* fr = NULL;
                for (size_t i = 0; i + 8 < n; i++)
                    if (!memcmp(d + i, "00dc", 4)) {
                        fr = d + i;
                        break;
                    }
                int jw = 0, jh = 0;
                char e2[64];
                uint8_t* px = fr ? jpeg_decode_rgba(fr + 8, rd32le(fr + 4), &jw, &jh, e2, sizeof e2) : NULL;
                CHECK(px && jw == w && jh == h, "o 1º quadro MJPEG decodifica (%dx%d)", jw, jh);
                free(px);
            }
        } else {
            double secs = 0;
            int frames = d ? mp4_frames(d, n, &secs) : -1;
            CHECK(ok && d && frames == nf && fabs(secs - nf / 24.0) < 0.1,
                  "MP4 H.264 (Media Foundation): %d quadros, %.2f s, %zu bytes, %.0f ms %s", frames, secs, n, dt * 1000,
                  err);
        }
        free(d);
        tl_remove_file(cases[c].path);
    }
    const char* why = NULL;
    CHECK(video_backend(VID_MPEG4, VCODEC_H264, &why) == VBACK_MF && video_backend(VID_AVI, VCODEC_MJPEG, &why) == VBACK_AVI &&
              video_backend(VID_WEBM, VCODEC_H264, &why) == VBACK_NONE,
          "quem grava cada combinação");
    printf("  ffmpeg.exe: %s\n", video_ffmpeg_path()[0] ? video_ffmpeg_path() : "(não encontrado)");
    free(rgba);
}

static void test_imageout_tlend(void) {
    printf("\n[saída: .tlend v27]\n");
    static Scene a, b;
    scene_init_default(&a);
    a.render.view_transform = VIEW_KHRONOS;
    a.render.look = LOOK_LOW;
    a.render.gamma = 1.7f;
    a.render.out.file_format = IMF_OPEN_EXR_MULTILAYER;
    a.render.out.color_depth = 32;
    a.render.out.exr_codec = EXR_PIZ;
    a.render.out.video_container = VID_MKV;
    a.render.out.video_codec = VCODEC_FFV1;
    a.render.out.use_overwrite = false;
    snprintf(a.render.out.filepath, sizeof a.render.out.filepath, "//saída com espaço/quadro_####");
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    CHECK(scene_save_file(&a, &v, "tlender_test_v27.tlend", err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, "tlender_test_v27.tlend", err, sizeof err), "abrir: %s", err);
    CHECK(b.render.view_transform == VIEW_KHRONOS && b.render.look == LOOK_LOW && fabsf(b.render.gamma - 1.7f) < 1e-6f,
          "vista, look e gama");
    const OutputSettings* o = &b.render.out;
    CHECK(o->file_format == IMF_OPEN_EXR_MULTILAYER && o->color_depth == 32 && o->exr_codec == EXR_PIZ &&
              o->video_container == VID_MKV && o->video_codec == VCODEC_FFV1 && !o->use_overwrite &&
              strcmp(o->filepath, "//saída com espaço/quadro_####") == 0,
          "saída: formato, codec, vídeo, caminho (%s)", o->filepath);
    scene_clear(&b);
    // an older file (no optional lines) keeps its view and gets the default output
    FILE* f = tl_fopen("tlender_test_v27.tlend", "rb");
    char* text = malloc(1 << 22);
    size_t n = f ? fread(text, 1, (1 << 22) - 1, f) : 0;
    if (f) fclose(f);
    text[n] = 0;
    f = tl_fopen("tlender_test_v26.tlend", "wb");
    for (char* line = text; *line;) {
        char* end = strchr(line, '\n');
        size_t len = end ? (size_t)(end - line) + 1 : strlen(line);
        if (!strncmp(line, "TLENDER ", 8)) fputs("TLENDER 20\n", f);
        else if (strncmp(line, "colormgmt ", 10) && strncmp(line, "output ", 7) && strncmp(line, "outpath ", 8))
            fwrite(line, 1, len, f);
        line += len;
    }
    fclose(f);
    free(text);
    CHECK(scene_load_file(&b, NULL, "tlender_test_v26.tlend", err, sizeof err), "abrir v20: %s", err);
    CHECK(b.render.view_transform == VIEW_KHRONOS && b.render.look == LOOK_NONE && b.render.gamma == 1.0f &&
              b.render.out.file_format == IMF_PNG && strcmp(b.render.out.filepath, "//render/") == 0,
          "v20: a vista que tinha, look/gama e saída padrão");
    scene_clear(&b);
    scene_clear(&a);
    tl_remove_file("tlender_test_v27.tlend");
    tl_remove_file("tlender_test_v26.tlend");
}

// imageout-export <folder>: a file per format/option + expected.bin (the test image: linear and display floats) for
// tools/imageout_verify.py
static int imageout_export(const char* dir) {
    ImoTest t;
    imo_test_make(&t, 150, 97);
    OutImage im = { t.w, t.h, t.lin, t.disp, t.alpha, "ViewLayer" };
    char path[512];
    snprintf(path, sizeof path, "%s/expected.bin", dir);
    FILE* f = tl_fopen(path, "wb");
    if (!f) return 1;
    int32_t wh[2] = { t.w, t.h };
    fwrite(wh, 4, 2, f);
    fwrite(t.lin, 4, (size_t)t.w * t.h * 3, f);
    fwrite(t.disp, 4, (size_t)t.w * t.h * 3, f);
    fclose(f);
    struct {
        const char* name;
        int fmt, mode, depth, opt;
    } files[] = {
        { "png8_rgba", IMF_PNG, IMC_RGBA, 8, 15 },   { "png16_rgb", IMF_PNG, IMC_RGB, 16, 90 },
        { "png8_bw", IMF_PNG, IMC_BW, 8, 50 },       { "jpeg90", IMF_JPEG, IMC_RGB, 8, 90 },
        { "jpeg_bw", IMF_JPEG, IMC_BW, 8, 90 },      { "bmp_rgb", IMF_BMP, IMC_RGB, 8, 0 },
        { "bmp_bw", IMF_BMP, IMC_BW, 8, 0 },         { "tga_rle", IMF_TARGA, IMC_RGBA, 8, 0 },
        { "tga_raw", IMF_TARGA_RAW, IMC_RGB, 8, 0 }, { "tiff8_none", IMF_TIFF, IMC_RGB, 8, TIFF_NONE },
        { "tiff16_deflate", IMF_TIFF, IMC_RGBA, 16, TIFF_DEFLATE }, { "tiff8_lzw", IMF_TIFF, IMC_RGB, 8, TIFF_LZW },
        { "tiff8_packbits", IMF_TIFF, IMC_RGBA, 8, TIFF_PACKBITS }, { "exr_half_zip", IMF_OPEN_EXR, IMC_RGBA, 16, EXR_ZIP },
        { "exr_float_none", IMF_OPEN_EXR, IMC_RGB, 32, EXR_NONE }, { "exr_half_rle", IMF_OPEN_EXR, IMC_RGBA, 16, EXR_RLE },
        { "exr_half_zips", IMF_OPEN_EXR, IMC_RGB, 16, EXR_ZIPS }, { "exr_half_piz", IMF_OPEN_EXR, IMC_RGBA, 16, EXR_PIZ },
        { "exr_float_piz", IMF_OPEN_EXR, IMC_RGB, 32, EXR_PIZ },  { "exr_bw", IMF_OPEN_EXR, IMC_BW, 16, EXR_ZIP },
        { "exrml_half_zip", IMF_OPEN_EXR_MULTILAYER, IMC_RGBA, 16, EXR_ZIP },
        { "exrml_float_piz", IMF_OPEN_EXR_MULTILAYER, IMC_RGBA, 32, EXR_PIZ },
        { "hdr", IMF_HDR, IMC_RGB, 32, 0 },          { "iris_rgba", IMF_IRIS, IMC_RGBA, 8, 0 },
        { "iris_bw", IMF_IRIS, IMC_BW, 8, 0 },       { "dpx10", IMF_DPX, IMC_RGB, 10, 0 },
        { "dpx16_rgba", IMF_DPX, IMC_RGBA, 16, 0 },  { "dpx8", IMF_DPX, IMC_RGB, 8, 0 },
        { "dpx12", IMF_DPX, IMC_RGB, 12, 0 },        { "dpx10_log", IMF_DPX, IMC_RGB, 10, 1 },
        { "dpx10_rgba", IMF_DPX, IMC_RGBA, 10, 0 },  { "dpx12_bw", IMF_DPX, IMC_BW, 12, 0 },
        { "cineon", IMF_CINEON, IMC_RGB, 10, 0 },    { "jp2_lossless", IMF_JPEG2000, IMC_RGB, 8, 100 },
        { "jp2_q80", IMF_JPEG2000, IMC_RGBA, 8, 80 }, { "j2k_16", IMF_JPEG2000, IMC_RGB, 16, 100 },
        { "webp_lossless", IMF_WEBP, IMC_RGBA, 8, 100 }, { "webp_rgb", IMF_WEBP, IMC_RGB, 8, 100 },
        { "webp_bw", IMF_WEBP, IMC_BW, 8, 100 },
    };
    int fails = 0;
    for (size_t i = 0; i < sizeof files / sizeof files[0]; i++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = files[i].fmt;
        o.color_mode = files[i].mode;
        o.color_depth = files[i].depth;
        o.compression = files[i].opt;
        o.quality = files[i].opt;
        o.exr_codec = files[i].opt;
        o.tiff_codec = files[i].opt;
        o.cineon_log = files[i].fmt == IMF_DPX && files[i].opt == 1;
        if (!strcmp(files[i].name, "j2k_16")) o.jpeg2k_codec = JP2_J2K;
        snprintf(path, sizeof path, "%s/%s%s", dir, files[i].name, imf_extension(o.file_format, &o));
        char err[160] = "";
        bool ok = image_write(path, &im, &o, err, sizeof err);
        printf("%-18s %s %s\n", files[i].name, ok ? "ok" : "FALHOU", err);
        fails += !ok;
    }
    // a 2-second movie of each writer that needs no ffmpeg: 48 frames at 24 fps
    struct {
        const char* name;
        int container, codec;
    } movies[] = { { "video_h264.mp4", VID_MPEG4, VCODEC_H264 }, { "video_h265.mp4", VID_MPEG4, VCODEC_H265 },
                   { "video_mjpeg.avi", VID_AVI, VCODEC_MJPEG }, { "video_png.avi", VID_AVI, VCODEC_PNG },
                   { "video_raw.avi", VID_AVI, VCODEC_RAW } };
    int w = 320, h = 180;
    uint8_t* rgba = malloc((size_t)w * h * 4);
    for (size_t m = 0; m < sizeof movies / sizeof movies[0]; m++) {
        OutputSettings o;
        output_settings_default(&o);
        o.file_format = IMF_FFMPEG;
        o.video_container = movies[m].container;
        o.video_codec = movies[m].codec;
        o.video_quality = VQ_HIGH;
        snprintf(path, sizeof path, "%s/%s", dir, movies[m].name);
        char err[192] = "";
        VideoWriter* v = video_open(path, &o, w, h, 24.0, err, sizeof err);
        bool ok = v != NULL;
        for (int f = 0; f < 48 && ok; f++) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    uint8_t* p = rgba + ((size_t)y * w + x) * 4;
                    p[0] = (uint8_t)(x * 255 / w);
                    p[1] = (uint8_t)(y * 255 / h);
                    p[2] = (uint8_t)(f * 5);
                    p[3] = 255;
                }
            ok = video_write_frame(v, rgba, err, sizeof err);
        }
        if (v) ok = video_close(v, err, sizeof err) && ok;
        printf("%-18s %s %s\n", movies[m].name, ok ? "ok" : "FALHOU", err);
        fails += !ok && movies[m].codec != VCODEC_H265; // HEVC needs the store's extension
    }
    free(rgba);
    imo_test_free(&t);
    return fails ? 1 : 0;
}

static void test_imageout_all(void) {
    test_imageout_paths();
    test_imageout_formats();
    test_imageout_video();
    test_imageout_tlend();
}

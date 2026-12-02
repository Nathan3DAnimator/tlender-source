// OpenEXR writer: single-part scanline files, half or float channels, compressions none / RLE / ZIPS / ZIP / PIZ
// (OpenEXR's own byte reordering + predictor before RLE and zlib; PIZ = the wavelet + Huffman of ImfPizCompressor).
// Single layer: channels R G B A (or Y); multilayer: "<layer>.Combined.R"..., which Blender reads as a render layer.
#include "imageout_internal.h"
#include "i18n.h"
#include "io_fbx_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint8_t* exr_piz_compress(const uint16_t* const* chan, const int* words_per_px, int nchan, int w, int rows,
                          size_t* out_len);

static void attr(OBuf* b, const char* name, const char* type, int size) {
    ob_put(b, name, strlen(name) + 1);
    ob_put(b, type, strlen(type) + 1);
    ob_u32le(b, (uint32_t)size);
}

static void exr_reorder_predict(const uint8_t* raw, size_t n, uint8_t* out) {
    uint8_t* t1 = out;
    uint8_t* t2 = out + (n + 1) / 2;
    for (size_t i = 0; i < n; i += 2) {
        *t1++ = raw[i];
        if (i + 1 < n) *t2++ = raw[i + 1];
    }
    int p = out[0];
    for (size_t i = 1; i < n; i++) {
        int d = (int)out[i] - p + (128 + 256);
        p = out[i];
        out[i] = (uint8_t)d;
    }
}

static size_t exr_rle(const uint8_t* in, size_t n, uint8_t* out) {
    const uint8_t* end = in + n;
    const uint8_t* runs = in;
    uint8_t* o = out;
    while (runs < end) {
        const uint8_t* re = runs + 1;
        while (re < end && *runs == *re && re - runs - 1 < 127) ++re;
        if (re - runs >= 3) {
            *o++ = (uint8_t)((re - runs) - 1);
            *o++ = *runs;
            runs = re;
        } else {
            while (re < end && ((re + 1 >= end || *re != *(re + 1)) || (re + 2 >= end || *(re + 1) != *(re + 2))) &&
                   re - runs < 127)
                ++re;
            *o++ = (uint8_t)(runs - re);
            while (runs < re) *o++ = *runs++;
        }
    }
    return (size_t)(o - out);
}

// A channel of the file: from the image's samples (src >= 0, half or float by the settings) or an extra one (float).
typedef struct ExrChan {
    char name[96];
    int src;             // index into the image's sample, -1: an extra channel
    const float* extra;
    int stride;
    bool half;
} ExrChan;

static int exr_chan_cmp(const void* a, const void* b) { return strcmp(((const ExrChan*)a)->name, ((const ExrChan*)b)->name); }

bool imo_exr(OBuf* b, const OutImage* im, const OutputSettings* o, bool multilayer, char* err, size_t cap) {
    int comps = imo_comps(o->color_mode);
    bool half = o->color_depth != 32;
    float* s = imo_samples(im, comps, true);
    if (!s) return false;
    int w = im->w, h = im->h;
    // channels sorted by name (EXR's order)
    const char* layer = im->layer && im->layer[0] ? im->layer : "ViewLayer";
    ExrChan chans[4 + OUT_EXTRA_MAX];
    int nch = 0;
    static const char* const RGBA[4] = { "R", "G", "B", "A" };
    for (int c = 0; c < comps; c++) {
        const char* n = comps == 1 ? (multilayer ? "V" : "Y") : RGBA[c];
        ExrChan* ch = &chans[nch++];
        if (multilayer) snprintf(ch->name, sizeof ch->name, "%s.Combined.%s", layer, n);
        else snprintf(ch->name, sizeof ch->name, "%s", n);
        ch->src = c;
        ch->extra = NULL;
        ch->stride = comps;
        ch->half = half;
    }
    bool long_names = false;
    for (int k = 0; multilayer && im->extra && k < im->extra_count && k < OUT_EXTRA_MAX; k++) {
        if (!im->extra[k].data || !im->extra[k].name[0]) continue;
        ExrChan* ch = &chans[nch++];
        snprintf(ch->name, sizeof ch->name, "%s", im->extra[k].name);
        ch->src = -1;
        ch->extra = im->extra[k].data;
        ch->stride = im->extra[k].stride > 0 ? im->extra[k].stride : 1;
        ch->half = false;
    }
    qsort(chans, (size_t)nch, sizeof chans[0], exr_chan_cmp);
    int bytes_px = 0; // of every channel of a pixel
    for (int k = 0; k < nch; k++) {
        bytes_px += chans[k].half ? 2 : 4;
        long_names = long_names || strlen(chans[k].name) > 31;
    }
    for (int k = 0; multilayer && im->attrs && k < im->attr_count; k++) long_names = long_names || strlen(im->attrs[k].name) > 31;
    static const int LINES[EXR_CODEC_COUNT] = { 1, 1, 1, 16, 32 };
    int codec = o->exr_codec >= 0 && o->exr_codec < EXR_CODEC_COUNT ? o->exr_codec : EXR_ZIP;
    int lines = LINES[codec];
    // header (version 2; bit 10 of the flags: names longer than 31 characters)
    uint8_t magic[8] = { 0x76, 0x2f, 0x31, 0x01, 2, 0, 0, 0 };
    if (long_names) magic[5] = 0x04;
    ob_put(b, magic, 8);
    if (multilayer) {
        static const char bmc[] = "Blender V2.55.1 and newer";
        attr(b, "BlenderMultiChannel", "string", (int)strlen(bmc));
        ob_put(b, bmc, strlen(bmc));
    }
    int chsize = 1;
    for (int k = 0; k < nch; k++) chsize += (int)strlen(chans[k].name) + 1 + 16;
    attr(b, "channels", "chlist", chsize);
    for (int k = 0; k < nch; k++) {
        ob_put(b, chans[k].name, strlen(chans[k].name) + 1);
        ob_u32le(b, chans[k].half ? 1 : 2);
        ob_u32le(b, 0);
        ob_u32le(b, 1);
        ob_u32le(b, 1);
    }
    ob_u8(b, 0);
    attr(b, "compression", "compression", 1);
    ob_u8(b, codec);
    for (int k = 0; multilayer && im->attrs && k < im->attr_count; k++) { // before "dataWindow": the names sort after "compression"
        if (!im->attrs[k].name[0] || !im->attrs[k].value || strcmp(im->attrs[k].name, "dataWindow") >= 0) continue;
        attr(b, im->attrs[k].name, "string", (int)strlen(im->attrs[k].value));
        ob_put(b, im->attrs[k].value, strlen(im->attrs[k].value));
    }
    attr(b, "dataWindow", "box2i", 16);
    ob_u32le(b, 0);
    ob_u32le(b, 0);
    ob_u32le(b, (uint32_t)(w - 1));
    ob_u32le(b, (uint32_t)(h - 1));
    attr(b, "displayWindow", "box2i", 16);
    ob_u32le(b, 0);
    ob_u32le(b, 0);
    ob_u32le(b, (uint32_t)(w - 1));
    ob_u32le(b, (uint32_t)(h - 1));
    attr(b, "lineOrder", "lineOrder", 1);
    ob_u8(b, 0);
    attr(b, "pixelAspectRatio", "float", 4);
    ob_f32le(b, 1.0f);
    attr(b, "screenWindowCenter", "v2f", 8);
    ob_f32le(b, 0.0f);
    ob_f32le(b, 0.0f);
    attr(b, "screenWindowWidth", "float", 4);
    ob_f32le(b, 1.0f);
    for (int k = 0; multilayer && im->attrs && k < im->attr_count; k++) { // the ones that sort after "dataWindow"
        if (!im->attrs[k].name[0] || !im->attrs[k].value || strcmp(im->attrs[k].name, "dataWindow") < 0) continue;
        attr(b, im->attrs[k].name, "string", (int)strlen(im->attrs[k].value));
        ob_put(b, im->attrs[k].value, strlen(im->attrs[k].value));
    }
    ob_u8(b, 0);
    int chunks = (h + lines - 1) / lines;
    size_t table = b->n;
    ob_zero(b, (size_t)chunks * 8);
    size_t block_cap = (size_t)w * bytes_px * lines;
    uint8_t* raw = malloc(block_cap);
    uint8_t* tmp = malloc(block_cap);
    uint8_t* enc = malloc(block_cap * 2 + 64);
    uint16_t* planes = codec == EXR_PIZ ? malloc(block_cap + 16) : NULL;
    bool ok = raw && tmp && enc && (codec != EXR_PIZ || planes);
    for (int ch = 0; ch < chunks && ok; ch++) {
        int y0 = ch * lines, y1 = y0 + lines < h ? y0 + lines : h;
        size_t n = 0;
        for (int y = y0; y < y1; y++)
            for (int k = 0; k < nch; k++) {
                const ExrChan* c = &chans[k];
                const float* row = c->src >= 0 ? s + (size_t)y * w * comps + c->src : c->extra + (size_t)y * w * c->stride;
                for (int x = 0; x < w; x++) {
                    float v = row[(size_t)x * c->stride];
                    if (c->half) {
                        uint16_t hv = imo_float_to_half(v);
                        raw[n++] = (uint8_t)hv;
                        raw[n++] = (uint8_t)(hv >> 8);
                    } else {
                        uint32_t u;
                        memcpy(&u, &v, 4);
                        raw[n++] = (uint8_t)u;
                        raw[n++] = (uint8_t)(u >> 8);
                        raw[n++] = (uint8_t)(u >> 16);
                        raw[n++] = (uint8_t)(u >> 24);
                    }
                }
            }
        const uint8_t* out = raw;
        size_t olen = n;
        uint8_t* zbuf = NULL;
        if (codec == EXR_RLE) {
            exr_reorder_predict(raw, n, tmp);
            olen = exr_rle(tmp, n, enc);
            out = enc;
        } else if (codec == EXR_ZIPS || codec == EXR_ZIP) {
            exr_reorder_predict(raw, n, tmp);
            zbuf = fbx_deflate(tmp, n, &olen);
            if (!zbuf) ok = false;
            out = zbuf;
        } else if (codec == EXR_PIZ) {
            // planar per channel: each channel's 16-bit words for every row of the block
            const uint16_t* chp[4 + OUT_EXTRA_MAX];
            int wpp[4 + OUT_EXTRA_MAX];
            size_t pos = 0;
            int rows = y1 - y0;
            size_t before = 0; // bytes of the channels before this one in a pixel row
            for (int k = 0; k < nch; k++) {
                int words = chans[k].half ? 1 : 2;
                chp[k] = planes + pos;
                wpp[k] = words;
                for (int y = 0; y < rows; y++) {
                    const uint8_t* line = raw + (size_t)y * w * bytes_px + before * w;
                    for (int i = 0; i < w * words; i++) planes[pos++] = (uint16_t)(line[i * 2] | line[i * 2 + 1] << 8);
                }
                before += (size_t)words * 2;
            }
            zbuf = exr_piz_compress(chp, wpp, nch, w, rows, &olen);
            if (!zbuf) ok = false;
            out = zbuf;
        }
        if (ok && olen >= n) { // not smaller: stored raw (the reader sees the uncompressed size)
            out = raw;
            olen = n;
        }
        uint64_t at = b->n;
        if (!b->fail)
            for (int i = 0; i < 8; i++) b->p[table + (size_t)ch * 8 + i] = (uint8_t)(at >> (8 * i));
        ob_u32le(b, (uint32_t)y0);
        ob_u32le(b, (uint32_t)olen);
        if (ok) ob_put(b, out, olen);
        free(zbuf);
    }
    free(raw);
    free(tmp);
    free(enc);
    free(planes);
    free(s);
    if (!ok && err && cap) snprintf(err, cap, "%s", N_("Memória insuficiente para salvar a imagem"));
    return ok;
}

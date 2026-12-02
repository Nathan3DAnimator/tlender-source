// Sound files (audio.h): our WAV and FLAC decoders, the resampler, the downmix, the WAV writer, the waveform peaks
// and the sound cache with its loader thread. Media Foundation's decoding is in audio_mf.c.
#include "audio.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

void audio_pcm_free(AudioPcm* p) {
    if (!p) return;
    free(p->data);
    memset(p, 0, sizeof *p);
}

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static uint16_t rd16(const uint8_t* p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static uint32_t rd32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

// ---------------------------------------------------------------------------------------------------------------------
// WAV
// ---------------------------------------------------------------------------------------------------------------------

bool audio_decode_wav(const uint8_t* b, size_t size, AudioPcm* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    if (size < 12 || memcmp(b, "RIFF", 4) != 0 || memcmp(b + 8, "WAVE", 4) != 0) {
        set_err(err, err_cap, N_("Não é um arquivo WAV"));
        return false;
    }
    int tag = -1, channels = 0, bits = 0, align = 0;
    uint32_t rate = 0;
    const uint8_t* data = NULL;
    size_t data_size = 0;
    size_t p = 12;
    while (p + 8 <= size) {
        uint32_t len = rd32(b + p + 4);
        const uint8_t* c = b + p + 8;
        size_t avail = size - (p + 8);
        if (memcmp(b + p, "fmt ", 4) == 0 && len >= 16 && avail >= 16) {
            tag = rd16(c);
            channels = rd16(c + 2);
            rate = rd32(c + 4);
            align = rd16(c + 12);
            bits = rd16(c + 14);
            if (tag == 0xFFFE && len >= 40 && avail >= 40) tag = rd16(c + 24); // WAVE_FORMAT_EXTENSIBLE: the subformat
        } else if (memcmp(b + p, "data", 4) == 0) {
            data = c;
            data_size = len > avail ? avail : len; // streamed files leave the size 0 or 0xFFFFFFFF: take what is there
            if (len == 0 || len == 0xFFFFFFFFu) data_size = avail;
            break;
        }
        size_t next = (size_t)len + (len & 1); // chunks are padded to even sizes
        if (next > avail) break;
        p += 8 + next;
    }
    if (tag < 0 || !data) {
        set_err(err, err_cap, N_("WAV sem os blocos fmt ou data"));
        return false;
    }
    bool is_float = tag == 3;
    if (!(tag == 1 || tag == 3) || channels < 1 || channels > 32 || rate < 1000 || rate > 768000 ||
        !(is_float ? (bits == 32 || bits == 64) : (bits == 8 || bits == 16 || bits == 24 || bits == 32))) {
        set_err(err, err_cap, N_("Codificação de WAV não suportada"));
        return false;
    }
    int bps = bits / 8;
    if (align < bps * channels) align = bps * channels;
    int64_t frames = (int64_t)(data_size / (size_t)align);
    float* o = malloc((size_t)(frames > 0 ? frames : 1) * channels * sizeof(float));
    if (!o) {
        set_err(err, err_cap, N_("Memória insuficiente"));
        return false;
    }
    for (int64_t f = 0; f < frames; f++) {
        const uint8_t* s = data + (size_t)f * align;
        for (int ch = 0; ch < channels; ch++, s += bps) {
            float v;
            if (is_float) {
                if (bits == 32) {
                    uint32_t u = rd32(s);
                    memcpy(&v, &u, 4);
                } else {
                    uint64_t u = (uint64_t)rd32(s) | ((uint64_t)rd32(s + 4) << 32);
                    double d;
                    memcpy(&d, &u, 8);
                    v = (float)d;
                }
            } else if (bits == 8) {
                v = ((int)s[0] - 128) / 128.0f;
            } else if (bits == 16) {
                v = (int16_t)rd16(s) / 32767.0f; // Blender's aud: 16 bits over 32767 (and the writer's inverse)
            } else if (bits == 24) {
                int32_t x = (int32_t)((uint32_t)s[0] << 8 | (uint32_t)s[1] << 16 | (uint32_t)s[2] << 24) >> 8;
                v = x / 8388608.0f;
            } else {
                v = (float)((double)(int32_t)rd32(s) / 2147483648.0);
            }
            o[f * channels + ch] = v;
        }
    }
    out->data = o;
    out->frames = frames;
    out->channels = channels;
    out->rate = (int)rate;
    snprintf(out->codec, sizeof out->codec, is_float ? "PCM float %d bits" : "PCM %d bits", bits);
    return true;
}

static void wr16(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void wr32(uint8_t* p, uint32_t v) {
    wr16(p, v);
    wr16(p + 2, v >> 16);
}

uint8_t* audio_wav_bytes(const float* data, int64_t frames, int channels, int rate, int format, size_t* size) {
    int bps = format == AUDIO_WAV_S16 ? 2 : format == AUDIO_WAV_S24 ? 3 : 4;
    uint64_t bytes = (uint64_t)frames * channels * bps;
    if (bytes > 0xFFFFFFFFull - 64) return NULL; // RIFF sizes are 32-bit
    uint8_t* b = malloc((size_t)bytes + 44);
    if (!b) return NULL;
    memcpy(b, "RIFF", 4);
    wr32(b + 4, (uint32_t)(36 + bytes));
    memcpy(b + 8, "WAVEfmt ", 8);
    wr32(b + 16, 16);
    wr16(b + 20, format == AUDIO_WAV_F32 ? 3 : 1);
    wr16(b + 22, (uint32_t)channels);
    wr32(b + 24, (uint32_t)rate);
    wr32(b + 28, (uint32_t)(rate * channels * bps));
    wr16(b + 32, (uint32_t)(channels * bps));
    wr16(b + 34, (uint32_t)(bps * 8));
    memcpy(b + 36, "data", 4);
    wr32(b + 40, (uint32_t)bytes);
    uint8_t* o = b + 44;
    int64_t n = frames * channels;
    for (int64_t i = 0; i < n; i++) {
        float v = data[i];
        if (format == AUDIO_WAV_F32) {
            uint32_t u;
            memcpy(&u, &v, 4);
            wr32(o, u);
            o += 4;
            continue;
        }
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        if (format == AUDIO_WAV_S16) {
            int x = (int)lrintf(v * 32767.0f);
            wr16(o, (uint32_t)(int16_t)x);
            o += 2;
        } else if (format == AUDIO_WAV_S24) {
            int32_t x = (int32_t)lrint(v * 8388607.0);
            o[0] = (uint8_t)x;
            o[1] = (uint8_t)(x >> 8);
            o[2] = (uint8_t)(x >> 16);
            o += 3;
        } else {
            int64_t x = llrint((double)v * 2147483647.0);
            wr32(o, (uint32_t)(int32_t)x);
            o += 4;
        }
    }
    *size = (size_t)bytes + 44;
    return b;
}

bool audio_write_wav(const char* path, const float* data, int64_t frames, int channels, int rate, int format, char* err,
                     size_t err_cap) {
    size_t size = 0;
    uint8_t* b = audio_wav_bytes(data, frames, channels, rate, format, &size);
    if (!b) {
        set_err(err, err_cap, N_("O som é longo demais para um arquivo WAV"));
        return false;
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(b, 1, size, f) == size;
    if (f) ok = fclose(f) == 0 && ok;
    free(b);
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        set_err(err, err_cap, N_("Não foi possível gravar o arquivo"));
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// FLAC (the format's specification, RFC 9639)
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Bits {
    const uint8_t* b;
    size_t size, pos; // pos in bits
    bool bad;
} Bits;

static uint32_t bits_get(Bits* r, int n) { // n <= 32
    if (n == 0) return 0;
    if (r->pos + (size_t)n > r->size * 8) {
        r->bad = true;
        r->pos = r->size * 8;
        return 0;
    }
    uint64_t v = 0;
    size_t byte = r->pos >> 3;
    int have = 0;
    int skip = (int)(r->pos & 7);
    while (have < n + skip && byte < r->size && have <= 56) {
        v = (v << 8) | r->b[byte++];
        have += 8;
    }
    v >>= (have - skip - n);
    r->pos += (size_t)n;
    return (uint32_t)(v & (n == 32 ? 0xFFFFFFFFull : ((1ull << n) - 1)));
}

static int32_t bits_sget(Bits* r, int n) {
    if (n == 0) return 0;
    uint32_t u = bits_get(r, n);
    if (n < 32 && (u & (1u << (n - 1)))) return (int32_t)(u | ~((1u << n) - 1));
    return (int32_t)u;
}

static uint32_t bits_unary(Bits* r) { // zeros before a one
    uint32_t q = 0;
    for (;;) {
        if (r->pos >= r->size * 8) {
            r->bad = true;
            return q;
        }
        size_t byte = r->pos >> 3;
        int bit = 7 - (int)(r->pos & 7);
        uint8_t v = (uint8_t)(r->b[byte] & ((1u << (bit + 1)) - 1));
        if (v) { // the one is in this byte
            int top = 31;
            while (!(v & (1u << top))) top--;
            q += (uint32_t)(bit - top);
            r->pos += (size_t)(bit - top + 1);
            return q;
        }
        q += (uint32_t)(bit + 1);
        r->pos += (size_t)(bit + 1);
        if (q > (1u << 26)) {
            r->bad = true;
            return q;
        }
    }
}

static void bits_align(Bits* r) { r->pos = (r->pos + 7) & ~(size_t)7; }

static bool flac_residual(Bits* r, int64_t* out, int block, int order) {
    int method = (int)bits_get(r, 2);
    if (method > 1) return false;
    int pbits = method == 0 ? 4 : 5, escape = method == 0 ? 15 : 31;
    int porder = (int)bits_get(r, 4);
    int parts = 1 << porder;
    if ((block >> porder) < order || (block & (parts - 1))) return false;
    int i = order;
    for (int p = 0; p < parts; p++) {
        int n = (block >> porder) - (p == 0 ? order : 0);
        int k = (int)bits_get(r, pbits);
        if (k == escape) {
            int raw = (int)bits_get(r, 5);
            for (int j = 0; j < n; j++) out[i++] = bits_sget(r, raw);
        } else {
            for (int j = 0; j < n; j++) {
                uint32_t q = bits_unary(r);
                uint64_t u = ((uint64_t)q << k) | bits_get(r, k);
                out[i++] = (int64_t)(u >> 1) ^ -(int64_t)(u & 1);
            }
        }
        if (r->bad) return false;
    }
    return true;
}

static bool flac_subframe(Bits* r, int64_t* s, int block, int bps) {
    if (bits_get(r, 1)) return false;
    int type = (int)bits_get(r, 6);
    int wasted = 0;
    if (bits_get(r, 1)) wasted = (int)bits_unary(r) + 1;
    bps -= wasted;
    if (bps <= 0 || bps > 33) return false;
    if (type == 0) { // constant
        int64_t v = bits_sget(r, bps > 32 ? 32 : bps);
        for (int i = 0; i < block; i++) s[i] = v;
    } else if (type == 1) { // verbatim
        for (int i = 0; i < block; i++) s[i] = bits_sget(r, bps > 32 ? 32 : bps);
    } else if (type >= 8 && type <= 12) { // fixed predictor
        int order = type & 7;
        if (order > block) return false;
        for (int i = 0; i < order; i++) s[i] = bits_sget(r, bps > 32 ? 32 : bps);
        if (!flac_residual(r, s, block, order)) return false;
        for (int i = order; i < block; i++) {
            switch (order) {
            case 1: s[i] += s[i - 1]; break;
            case 2: s[i] += 2 * s[i - 1] - s[i - 2]; break;
            case 3: s[i] += 3 * s[i - 1] - 3 * s[i - 2] + s[i - 3]; break;
            case 4: s[i] += 4 * s[i - 1] - 6 * s[i - 2] + 4 * s[i - 3] - s[i - 4]; break;
            default: break;
            }
        }
    } else if (type >= 32) { // LPC
        int order = (type & 31) + 1;
        if (order > block) return false;
        for (int i = 0; i < order; i++) s[i] = bits_sget(r, bps > 32 ? 32 : bps);
        int prec = (int)bits_get(r, 4) + 1;
        if (prec == 16) return false;
        int shift = bits_sget(r, 5);
        if (shift < 0) shift = 0;
        int32_t coef[32];
        for (int i = 0; i < order; i++) coef[i] = bits_sget(r, prec);
        if (!flac_residual(r, s, block, order)) return false;
        for (int i = order; i < block; i++) {
            int64_t sum = 0;
            for (int j = 0; j < order; j++) sum += (int64_t)coef[j] * s[i - 1 - j];
            s[i] += sum >> shift;
        }
    } else {
        return false;
    }
    if (wasted)
        for (int i = 0; i < block; i++) s[i] *= (int64_t)1 << wasted;
    return !r->bad;
}

static const uint8_t* flac_skip_id3(const uint8_t* b, size_t* size) {
    if (*size >= 10 && memcmp(b, "ID3", 3) == 0) {
        size_t len = ((size_t)(b[6] & 127) << 21) | ((size_t)(b[7] & 127) << 14) | ((size_t)(b[8] & 127) << 7) | (b[9] & 127);
        len += 10 + ((b[5] & 0x10) ? 10 : 0);
        if (len < *size) {
            *size -= len;
            return b + len;
        }
    }
    return b;
}

bool audio_decode_flac(const uint8_t* bytes, size_t size, AudioPcm* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    const uint8_t* b = flac_skip_id3(bytes, &size);
    if (size < 42 || memcmp(b, "fLaC", 4) != 0) {
        set_err(err, err_cap, N_("Não é um arquivo FLAC"));
        return false;
    }
    size_t p = 4;
    int rate = 0, channels = 0, bps = 0, max_block = 0;
    uint64_t total = 0;
    for (;;) { // metadata blocks
        if (p + 4 > size) {
            set_err(err, err_cap, N_("Arquivo FLAC incompleto"));
            return false;
        }
        bool last = (b[p] & 0x80) != 0;
        int type = b[p] & 0x7F;
        size_t len = ((size_t)b[p + 1] << 16) | ((size_t)b[p + 2] << 8) | b[p + 3];
        const uint8_t* m = b + p + 4;
        if (p + 4 + len > size) {
            set_err(err, err_cap, N_("Arquivo FLAC incompleto"));
            return false;
        }
        if (type == 0 && len >= 34) {
            max_block = (m[2] << 8) | m[3];
            rate = (int)(((uint32_t)m[10] << 12) | ((uint32_t)m[11] << 4) | (m[12] >> 4));
            channels = ((m[12] >> 1) & 7) + 1;
            bps = (((m[12] & 1) << 4) | (m[13] >> 4)) + 1;
            total = ((uint64_t)(m[13] & 15) << 32) | ((uint64_t)m[14] << 24) | ((uint64_t)m[15] << 16) |
                    ((uint64_t)m[16] << 8) | m[17];
        }
        p += 4 + len;
        if (last) break;
    }
    if (rate <= 0 || channels <= 0 || bps < 4 || bps > 32) {
        set_err(err, err_cap, N_("FLAC sem STREAMINFO"));
        return false;
    }
    if (max_block < 16) max_block = 65535;
    int64_t cap = total ? (int64_t)total : (int64_t)((size - p) / 2 / channels + 4096);
    float* o = malloc((size_t)(cap > 0 ? cap : 1) * channels * sizeof(float));
    int64_t* tmp = malloc((size_t)65536 * 8 * sizeof(int64_t));
    if (!o || !tmp) {
        free(o);
        free(tmp);
        set_err(err, err_cap, N_("Memória insuficiente"));
        return false;
    }
    int64_t frames = 0;
    static const int BS[16] = { 0, 192, 576, 1152, 2304, 4608, -1, -2, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768 };
    static const int SS[8] = { 0, 8, 12, 0, 16, 20, 24, 32 };
    while (p + 2 <= size) {
        if (!(b[p] == 0xFF && (b[p + 1] & 0xFE) == 0xF8)) {
            p++;
            continue;
        }
        Bits r = { b, size, p * 8, false };
        bits_get(&r, 16);
        int bcode = (int)bits_get(&r, 4), rcode = (int)bits_get(&r, 4);
        int chan = (int)bits_get(&r, 4), scode = (int)bits_get(&r, 3);
        bits_get(&r, 1);
        // the frame or sample number, UTF-8 coded
        uint32_t lead = bits_get(&r, 8);
        int extra = 0;
        while (extra < 7 && (lead & (0x80u >> extra))) extra++;
        if (extra == 1 || extra > 7) {
            p++;
            continue;
        }
        for (int k = 1; k < extra; k++) bits_get(&r, 8);
        int block = BS[bcode];
        if (block == -1) block = (int)bits_get(&r, 8) + 1;
        else if (block == -2) block = (int)bits_get(&r, 16) + 1;
        if (rcode == 12) bits_get(&r, 8);
        else if (rcode == 13 || rcode == 14) bits_get(&r, 16);
        bits_get(&r, 8); // CRC-8
        int fbps = scode ? SS[scode] : bps;
        int nch = chan < 8 ? chan + 1 : 2;
        if (r.bad || block <= 0 || block > 65535 || rcode == 15 || scode == 3 || chan > 10 || nch != channels || !fbps) {
            p++;
            continue;
        }
        bool ok = true;
        for (int c = 0; c < nch && ok; c++) {
            int sb = fbps + ((chan == 8 && c == 1) || (chan == 9 && c == 0) || (chan == 10 && c == 1) ? 1 : 0);
            ok = flac_subframe(&r, tmp + (size_t)c * 65536, block, sb);
        }
        if (!ok) {
            p++;
            continue;
        }
        bits_align(&r);
        bits_get(&r, 16); // CRC-16
        if (r.bad) break;
        int64_t* s0 = tmp;
        int64_t* s1 = tmp + 65536;
        for (int i = 0; i < block; i++) {
            if (chan == 8) s1[i] = s0[i] - s1[i];
            else if (chan == 9) s0[i] = s0[i] + s1[i];
            else if (chan == 10) {
                int64_t mid = s0[i] * 2 | (s1[i] & 1), side = s1[i];
                s0[i] = (mid + side) >> 1;
                s1[i] = (mid - side) >> 1;
            }
        }
        if (frames + block > cap) {
            int64_t nc = (frames + block) * 2;
            float* no = realloc(o, (size_t)nc * channels * sizeof(float));
            if (!no) break;
            o = no;
            cap = nc;
        }
        double scale = fbps == 16 ? 1.0 / 32767.0 : 1.0 / (double)((int64_t)1 << (fbps - 1)); // aud's 16-bit scale
        for (int i = 0; i < block; i++)
            for (int c = 0; c < nch; c++) o[(frames + i) * channels + c] = (float)((double)tmp[(size_t)c * 65536 + i] * scale);
        frames += block;
        p = r.pos >> 3;
        if (total && (uint64_t)frames >= total) break;
    }
    free(tmp);
    if (total && (uint64_t)frames > total) frames = (int64_t)total;
    if (frames == 0) {
        free(o);
        set_err(err, err_cap, N_("FLAC sem quadros de áudio"));
        return false;
    }
    out->data = o;
    out->frames = frames;
    out->channels = channels;
    out->rate = rate;
    snprintf(out->codec, sizeof out->codec, "FLAC %d bits", bps);
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Any file
// ---------------------------------------------------------------------------------------------------------------------

static uint8_t* read_file(const char* path, size_t* size) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 1 << 20, n = 0;
    uint8_t* b = malloc(cap);
    while (b) {
        if (n == cap) {
            if (cap > ((size_t)1 << 31)) break; // 2 GB files go through Media Foundation
            uint8_t* nb = realloc(b, cap * 2);
            if (!nb) {
                free(b);
                b = NULL;
                break;
            }
            b = nb;
            cap *= 2;
        }
        size_t got = fread(b + n, 1, cap - n, f);
        if (!got) break;
        n += got;
    }
    fclose(f);
    *size = n;
    return b;
}

const char* audio_file_extensions(void) { return "wav;flac;mp3;ogg;oga;m4a;aac;mp4;wma;aif;aiff;opus;mka;webm"; }

bool audio_decode_file(const char* path, AudioPcm* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    size_t size = 0;
    uint8_t* b = read_file(path, &size);
    if (!b) {
        set_err(err, err_cap, N_("Arquivo não encontrado"));
        return false;
    }
    bool ok = false, tried = false;
    size_t s2 = size;
    const uint8_t* fb = flac_skip_id3(b, &s2);
    if (size >= 12 && memcmp(b, "RIFF", 4) == 0 && memcmp(b + 8, "WAVE", 4) == 0) {
        ok = audio_decode_wav(b, size, out, err, err_cap);
        tried = true;
    } else if (s2 >= 4 && memcmp(fb, "fLaC", 4) == 0) {
        ok = audio_decode_flac(b, size, out, err, err_cap);
        tried = true;
    }
    free(b);
    if (!ok) {
        char e2[160] = "";
        ok = audio_decode_mf(path, out, e2, sizeof e2);
        if (!ok && !tried) set_err(err, err_cap, e2);
    }
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Resampling and downmix
// ---------------------------------------------------------------------------------------------------------------------

#define RS_HALF 32       // taps each side (at the cutoff)
#define RS_PHASES 512    // kernel table resolution per unit
static float s_kernel[RS_HALF * RS_PHASES + 2];
static volatile int32_t s_kernel_ready;

static double bessel_i0(double x) {
    double sum = 1.0, term = 1.0, q = x * x / 4.0;
    for (int k = 1; k < 64; k++) {
        term *= q / ((double)k * k);
        sum += term;
        if (term < sum * 1e-17) break;
    }
    return sum;
}

static void kernel_init(void) {
    if (tl_atomic_load(&s_kernel_ready)) return;
    const double beta = 9.0, i0b = bessel_i0(beta);
    for (int i = 0; i <= RS_HALF * RS_PHASES + 1; i++) {
        double u = (double)i / RS_PHASES;
        double sinc = u == 0.0 ? 1.0 : sin(3.14159265358979323846 * u) / (3.14159265358979323846 * u);
        double t = u / RS_HALF;
        double win = t >= 1.0 ? 0.0 : bessel_i0(beta * sqrt(1.0 - t * t)) / i0b;
        s_kernel[i] = (float)(sinc * win);
    }
    tl_atomic_store(&s_kernel_ready, 1);
}

static inline float kernel_at(double u) { // u >= 0 in kernel units
    double x = u * RS_PHASES;
    int i = (int)x;
    if (i >= RS_HALF * RS_PHASES) return 0.0f;
    float f = (float)(x - i);
    return s_kernel[i] + (s_kernel[i + 1] - s_kernel[i]) * f;
}

typedef struct ResampleJob {
    const float* in;
    float* out;
    int64_t in_frames, out_frames;
    int channels;
    double step, fc; // input samples per output sample, cutoff (<= 1)
    int64_t chunk;
} ResampleJob;

static void resample_chunk(void* arg, int index) {
    ResampleJob* j = arg;
    int64_t a = (int64_t)index * j->chunk, b = a + j->chunk;
    if (b > j->out_frames) b = j->out_frames;
    double half = RS_HALF / j->fc; // input samples each side
    for (int64_t k = a; k < b; k++) {
        double x = (double)k * j->step;
        int64_t lo = (int64_t)ceil(x - half), hi = (int64_t)floor(x + half);
        if (lo < 0) lo = 0;
        if (hi > j->in_frames - 1) hi = j->in_frames - 1;
        float acc[8] = { 0 };
        float wsum = 0.0f;
        for (int64_t i = lo; i <= hi; i++) {
            float w = kernel_at(fabs(x - (double)i) * j->fc);
            wsum += w;
            const float* s = j->in + i * j->channels;
            for (int c = 0; c < j->channels; c++) acc[c] += s[c] * w;
        }
        (void)wsum;
        float* o = j->out + k * j->channels;
        for (int c = 0; c < j->channels; c++) o[c] = acc[c] * (float)j->fc;
    }
}

bool audio_resample(const float* in, int64_t frames, int channels, int src_rate, int dst_rate, float** out,
                    int64_t* out_frames) {
    *out = NULL;
    *out_frames = 0;
    if (channels < 1 || channels > 8 || src_rate <= 0 || dst_rate <= 0 || frames < 0) return false;
    int64_t n = src_rate == dst_rate ? frames : (int64_t)llround((double)frames * dst_rate / src_rate);
    float* o = malloc((size_t)(n > 0 ? n : 1) * channels * sizeof(float));
    if (!o) return false;
    if (src_rate == dst_rate) {
        if (n) memcpy(o, in, (size_t)n * channels * sizeof(float));
    } else if (n > 0) {
        kernel_init();
        ResampleJob j = { in, o, frames, n, channels, (double)src_rate / dst_rate,
                          dst_rate < src_rate ? (double)dst_rate / src_rate * 0.97 : 0.97, 8192 };
        int chunks = (int)((n + j.chunk - 1) / j.chunk);
        tl_parallel_for(chunks, resample_chunk, &j);
    }
    *out = o;
    *out_frames = n;
    return true;
}

int audio_downmix(const float* in, int64_t frames, int channels, float* out) {
    if (channels <= 2) {
        if (out != in) memmove(out, in, (size_t)frames * channels * sizeof(float));
        return channels;
    }
    const float h = 0.70710678f;
    for (int64_t f = 0; f < frames; f++) {
        const float* s = in + f * channels;
        float l, r;
        switch (channels) {
        case 3: l = s[0] + h * s[2]; r = s[1] + h * s[2]; break;                 // FL FR FC
        case 4: l = s[0] + h * s[2]; r = s[1] + h * s[3]; break;                 // FL FR BL BR
        case 5: l = s[0] + h * s[2] + h * s[3]; r = s[1] + h * s[2] + h * s[4]; break; // FL FR FC BL BR
        case 6: l = s[0] + h * s[2] + h * s[4]; r = s[1] + h * s[2] + h * s[5]; break; // 5.1: FL FR FC LFE BL BR
        case 8: l = s[0] + h * s[2] + h * (s[4] + s[6]); r = s[1] + h * s[2] + h * (s[5] + s[7]); break; // 7.1
        default:
            l = r = 0.0f;
            for (int c = 0; c < channels; c++) {
                if (c & 1) r += s[c];
                else l += s[c];
            }
            l /= (float)((channels + 1) / 2);
            r /= (float)(channels / 2);
            break;
        }
        out[f * 2] = l;
        out[f * 2 + 1] = r;
    }
    return 2;
}

// ---------------------------------------------------------------------------------------------------------------------
// Peaks
// ---------------------------------------------------------------------------------------------------------------------

static int16_t q16(float v) {
    if (v > 1.0f) v = 1.0f;
    if (v < -1.0f) v = -1.0f;
    return (int16_t)lrintf(v * 32767.0f);
}

void audio_peaks_free(AudioPeaks* p) {
    for (int l = 0; l < p->levels; l++) {
        free(p->level[l].minmax);
        free(p->level[l].rms);
    }
    memset(p, 0, sizeof *p);
}

typedef struct PeakJob {
    const float* data;
    int64_t frames;
    int channels;
    AudioPeakLevel* l0;
} PeakJob;

static void peak_bucket_chunk(void* arg, int index) {
    PeakJob* j = arg;
    int64_t b0 = (int64_t)index * 4096, b1 = b0 + 4096;
    if (b1 > j->l0->count) b1 = j->l0->count;
    for (int64_t k = b0; k < b1; k++) {
        int64_t a = k * AUDIO_PEAK_BASE, e = a + AUDIO_PEAK_BASE;
        if (e > j->frames) e = j->frames;
        float mn = 1e9f, mx = -1e9f;
        double sq = 0.0;
        for (int64_t i = a * j->channels; i < e * j->channels; i++) {
            float v = j->data[i];
            if (v < mn) mn = v;
            if (v > mx) mx = v;
            sq += (double)v * v;
        }
        int64_t n = (e - a) * j->channels;
        if (n <= 0) mn = mx = 0.0f;
        j->l0->minmax[2 * k] = q16(mn);
        j->l0->minmax[2 * k + 1] = q16(mx);
        double r = n > 0 ? sqrt(sq / (double)n) : 0.0;
        j->l0->rms[k] = (uint16_t)(r >= 1.0 ? 65535 : lrint(r * 65535.0));
    }
}

void audio_peaks_build(const float* data, int64_t frames, int channels, AudioPeaks* out) {
    memset(out, 0, sizeof *out);
    if (frames <= 0 || channels <= 0) return;
    int64_t count = (frames + AUDIO_PEAK_BASE - 1) / AUDIO_PEAK_BASE;
    for (int l = 0; l < AUDIO_PEAK_LEVELS && count > 0; l++) {
        AudioPeakLevel* L = &out->level[l];
        L->count = count;
        L->minmax = malloc((size_t)count * 2 * sizeof(int16_t));
        L->rms = malloc((size_t)count * sizeof(uint16_t));
        if (!L->minmax || !L->rms) {
            free(L->minmax);
            free(L->rms);
            L->minmax = NULL;
            L->rms = NULL;
            L->count = 0;
            break;
        }
        out->levels = l + 1;
        if (l == 0) {
            PeakJob j = { data, frames, channels, L };
            tl_parallel_for((int)((count + 4095) / 4096), peak_bucket_chunk, &j);
        } else {
            const AudioPeakLevel* P = &out->level[l - 1];
            for (int64_t k = 0; k < count; k++) {
                int64_t a = 2 * k, b = a + 1 < P->count ? a + 1 : a;
                int16_t mn = P->minmax[2 * a] < P->minmax[2 * b] ? P->minmax[2 * a] : P->minmax[2 * b];
                int16_t mx = P->minmax[2 * a + 1] > P->minmax[2 * b + 1] ? P->minmax[2 * a + 1] : P->minmax[2 * b + 1];
                L->minmax[2 * k] = mn;
                L->minmax[2 * k + 1] = mx;
                double ra = P->rms[a] / 65535.0, rb = P->rms[b] / 65535.0;
                L->rms[k] = (uint16_t)lrint(sqrt((ra * ra + rb * rb) * 0.5) * 65535.0);
            }
        }
        if (count == 1) break;
        count = (count + 1) / 2;
    }
}

bool audio_peaks_range(const AudioPeaks* p, int64_t a, int64_t b, float* mn, float* mx, float* rms) {
    if (!p || p->levels == 0 || b <= a) return false;
    if (a < 0) a = 0;
    int64_t span = b - a;
    int l = 0;
    while (l + 1 < p->levels && ((int64_t)AUDIO_PEAK_BASE << (l + 1)) <= span) l++;
    const AudioPeakLevel* L = &p->level[l];
    int64_t bs = (int64_t)AUDIO_PEAK_BASE << l;
    int64_t k0 = a / bs, k1 = (b - 1) / bs;
    if (k0 >= L->count) return false;
    if (k1 >= L->count) k1 = L->count - 1;
    int lo = 32767, hi = -32767;
    double sq = 0.0;
    for (int64_t k = k0; k <= k1; k++) {
        if (L->minmax[2 * k] < lo) lo = L->minmax[2 * k];
        if (L->minmax[2 * k + 1] > hi) hi = L->minmax[2 * k + 1];
        double r = L->rms[k] / 65535.0;
        sq += r * r;
    }
    *mn = lo / 32767.0f;
    *mx = hi / 32767.0f;
    *rms = (float)sqrt(sq / (double)(k1 - k0 + 1));
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The sound cache
// ---------------------------------------------------------------------------------------------------------------------

#define CACHE_MAX 512
static AudioSound* s_cache[CACHE_MAX];
static int s_cache_count;
static volatile int32_t s_lock;
static volatile int32_t s_rate = AUDIO_DEFAULT_RATE;
static volatile int32_t s_refresh;
static volatile int32_t s_serial;
static AudioSound* s_queue[CACHE_MAX];
static int s_queue_count;
static TlThread* s_loader;
static volatile int32_t s_loader_running;

static void lock(void) {
    while (!tl_atomic_cas(&s_lock, 0, 1)) tl_cpu_relax();
}
static void unlock(void) { tl_atomic_store(&s_lock, 0); }

int audio_engine_rate(void) { return tl_atomic_load(&s_rate); }

static void free_sound(AudioSound* s) {
    if (!s) return;
    free(s->data);
    audio_peaks_free(&s->peaks);
    free(s);
}

void audio_sound_release(AudioSound* s) {
    if (s && tl_atomic_add(&s->refs, -1) == 0) free_sound(s);
}

static void file_stamp(const char* path, uint64_t* size, uint64_t* time) {
    *size = *time = 0;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return;
    _fseeki64(f, 0, SEEK_END);
    *size = (uint64_t)_ftelli64(f);
    // the stamp: the size and a hash of the first 4 KB (a file rewritten with other audio changes its header)
    _fseeki64(f, 0, SEEK_SET);
    uint8_t head[4096];
    size_t n = fread(head, 1, sizeof head, f);
    fclose(f);
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ head[i]) * 1099511628211ull;
    *time = h;
}

static void load_sound(AudioSound* s) {
    AudioPcm pcm;
    char err[160] = "";
    if (!audio_decode_file(s->path, &pcm, err, sizeof err)) {
        snprintf(s->error, sizeof s->error, "%s", err[0] ? err : N_("Não foi possível decodificar o arquivo"));
        tl_atomic_store(&s->state, AUDIO_SOUND_ERROR);
        return;
    }
    s->src_rate = pcm.rate;
    s->src_channels = pcm.channels;
    snprintf(s->codec, sizeof s->codec, "%s", pcm.codec);
    int ch = audio_downmix(pcm.data, pcm.frames, pcm.channels, pcm.data);
    float* data = NULL;
    int64_t frames = 0;
    if (!audio_resample(pcm.data, pcm.frames, ch, pcm.rate, s->rate, &data, &frames)) {
        audio_pcm_free(&pcm);
        snprintf(s->error, sizeof s->error, "%s", N_("Memória insuficiente"));
        tl_atomic_store(&s->state, AUDIO_SOUND_ERROR);
        return;
    }
    audio_pcm_free(&pcm);
    s->data = data;
    s->frames = frames;
    s->channels = ch;
    s->duration = (double)frames / s->rate;
    s->serial = (uint32_t)tl_atomic_add(&s_serial, 1);
    tl_atomic_store(&s->state, AUDIO_SOUND_READY);
    audio_peaks_build(s->data, s->frames, s->channels, &s->peaks);
    tl_atomic_store(&s->peaks_ready, 1);
}

static int loader_main(void* arg) {
    (void)arg;
    for (;;) {
        lock();
        AudioSound* s = s_queue_count ? s_queue[0] : NULL;
        if (s) memmove(s_queue, s_queue + 1, (size_t)(--s_queue_count) * sizeof s_queue[0]);
        else tl_atomic_store(&s_loader_running, 0);
        unlock();
        if (!s) return 0;
        load_sound(s);
        audio_sound_release(s); // the queue's reference
    }
}

static void start_loader(void) {
    // called with the lock held
    if (tl_atomic_load(&s_loader_running)) return;
    if (s_loader) { // the last one ended: join it outside the hot path
        TlThread* t = s_loader;
        s_loader = NULL;
        unlock();
        tl_thread_join(t);
        lock();
        if (tl_atomic_load(&s_loader_running)) return;
    }
    tl_atomic_store(&s_loader_running, 1);
    s_loader = tl_thread_start(loader_main, NULL);
    if (!s_loader) tl_atomic_store(&s_loader_running, 0);
}

static AudioSound* new_sound(const char* path) {
    AudioSound* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    snprintf(s->path, sizeof s->path, "%s", path);
    s->rate = audio_engine_rate();
    s->refs = 1; // the cache's
    s->state = AUDIO_SOUND_LOADING;
    return s;
}

AudioSound* audio_sound_acquire(const char* path) {
    if (!path || !path[0]) return NULL;
    bool refresh = tl_atomic_load(&s_refresh) != 0;
    uint64_t fsize = 0, ftime = 0;
    lock();
    for (int i = 0; i < s_cache_count; i++) {
        AudioSound* s = s_cache[i];
        if (strcmp(s->path, path) != 0) continue;
        if (refresh && strncmp(path, "gen:", 4) != 0 && tl_atomic_load(&s->state) != AUDIO_SOUND_LOADING) {
            unlock();
            file_stamp(path, &fsize, &ftime);
            lock();
            if ((fsize != s->file_size || ftime != s->file_time) && i < s_cache_count && s_cache[i] == s) {
                s_cache[i] = s_cache[--s_cache_count]; // changed on disk: a new load (holders keep the old one)
                unlock();
                audio_sound_release(s);
                lock();
                break;
            }
        }
        tl_atomic_add(&s->refs, 1);
        unlock();
        return s;
    }
    if (s_cache_count >= CACHE_MAX) {
        unlock();
        return NULL;
    }
    AudioSound* s = new_sound(path);
    if (!s) {
        unlock();
        return NULL;
    }
    s_cache[s_cache_count++] = s;
    tl_atomic_add(&s->refs, 2); // the caller's and the queue's
    if (s_queue_count < CACHE_MAX) {
        s_queue[s_queue_count++] = s;
        start_loader();
    } else {
        tl_atomic_add(&s->refs, -1);
    }
    unlock();
    file_stamp(path, &s->file_size, &s->file_time);
    return s;
}

bool audio_sound_wait(AudioSound* s) {
    if (!s) return false;
    while (tl_atomic_load(&s->state) == AUDIO_SOUND_LOADING) tl_sleep_seconds(0.001);
    while (tl_atomic_load(&s->state) == AUDIO_SOUND_READY && !tl_atomic_load(&s->peaks_ready)) tl_sleep_seconds(0.001);
    return tl_atomic_load(&s->state) == AUDIO_SOUND_READY;
}

AudioSound* audio_sound_load_now(const char* path) {
    AudioSound* s = audio_sound_acquire(path);
    if (s) audio_sound_wait(s);
    return s;
}

AudioSound* audio_sound_from_samples(const char* key, const float* data, int64_t frames, int channels, int rate) {
    AudioSound* s = new_sound(key);
    if (!s) return NULL;
    float* in = malloc((size_t)(frames > 0 ? frames : 1) * channels * sizeof(float));
    if (!in) {
        free(s);
        return NULL;
    }
    memcpy(in, data, (size_t)frames * channels * sizeof(float));
    int ch = audio_downmix(in, frames, channels, in);
    float* o = NULL;
    int64_t n = 0;
    if (!audio_resample(in, frames, ch, rate, s->rate, &o, &n)) {
        free(in);
        free(s);
        return NULL;
    }
    free(in);
    s->data = o;
    s->frames = n;
    s->channels = ch;
    s->src_rate = rate;
    s->src_channels = channels;
    s->duration = (double)n / s->rate;
    snprintf(s->codec, sizeof s->codec, "%s", "generated");
    s->serial = (uint32_t)tl_atomic_add(&s_serial, 1);
    audio_peaks_build(s->data, s->frames, s->channels, &s->peaks);
    s->peaks_ready = 1;
    s->state = AUDIO_SOUND_READY;
    lock();
    for (int i = 0; i < s_cache_count; i++) // replaces a sound with the same key
        if (strcmp(s_cache[i]->path, key) == 0) {
            AudioSound* old = s_cache[i];
            s_cache[i] = s_cache[--s_cache_count];
            unlock();
            audio_sound_release(old);
            lock();
            break;
        }
    if (s_cache_count < CACHE_MAX) {
        s_cache[s_cache_count++] = s;
        tl_atomic_add(&s->refs, 1);
    }
    unlock();
    return s;
}

void audio_cache_refresh(void) {
    tl_atomic_store(&s_refresh, 1);
    // drop the sounds nobody uses (the cache's own reference only)
    lock();
    for (int i = 0; i < s_cache_count;) {
        AudioSound* s = s_cache[i];
        if (tl_atomic_load(&s->refs) == 1 && tl_atomic_load(&s->state) != AUDIO_SOUND_LOADING) {
            s_cache[i] = s_cache[--s_cache_count];
            unlock();
            audio_sound_release(s);
            lock();
        } else {
            i++;
        }
    }
    unlock();
}

int audio_cache_loading(void) {
    int n = 0;
    lock();
    for (int i = 0; i < s_cache_count; i++)
        if (tl_atomic_load(&s_cache[i]->state) == AUDIO_SOUND_LOADING ||
            (tl_atomic_load(&s_cache[i]->state) == AUDIO_SOUND_READY && !tl_atomic_load(&s_cache[i]->peaks_ready)))
            n++;
    unlock();
    return n;
}

void audio_set_engine_rate(int rate) {
    if (rate < 8000 || rate > 384000 || rate == audio_engine_rate()) return;
    tl_atomic_store(&s_rate, rate);
    lock();
    while (s_cache_count > 0) {
        AudioSound* s = s_cache[--s_cache_count];
        unlock();
        audio_sound_release(s);
        lock();
    }
    unlock();
}

void audio_cache_shutdown(void) {
    lock();
    while (s_queue_count > 0) { // the ones not started yet
        AudioSound* s = s_queue[--s_queue_count];
        tl_atomic_store(&s->state, AUDIO_SOUND_ERROR);
        unlock();
        audio_sound_release(s);
        lock();
    }
    TlThread* t = s_loader;
    s_loader = NULL;
    unlock();
    if (t) tl_thread_join(t);
    lock();
    while (s_cache_count > 0) {
        AudioSound* s = s_cache[--s_cache_count];
        unlock();
        audio_sound_release(s);
        lock();
    }
    unlock();
}

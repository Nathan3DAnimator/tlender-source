// Sound decoding through Windows' Media Foundation (audio.h): the Source Reader converts any audio stream it knows
// (MP3, AAC, WMA, ALAC, FLAC, and Ogg Vorbis / Opus with Microsoft's Web Media Extensions) to 32-bit float PCM at the
// file's own rate and channel count.
#include "packfile.h"
#include "audio.h"
#include "i18n.h"
#include "platform.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define COBJMACROS
#define INITGUID
#include <windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mferror.h>
#include <shlwapi.h>

#pragma comment(lib, "shlwapi.lib")
#pragma comment(lib, "mfuuid.lib") // IID_IMFAttributes

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

// MP3 gapless playback: the Xing / Info frame's LAME tag gives the encoder delay and padding. Media Foundation's
// decoder plays the Info frame as one frame of silence and keeps the delay; ffmpeg (Blender) skips both. Measured
// on files written by Blender's ffmpeg: the content starts 1 sample after the encoder delay of the stream that follows
// the Info frame (ffmpeg's 529 samples of decoder delay against Media Foundation's 528). Returns false without a tag.
static bool mp3_gapless(const char* path, int64_t* skip, int64_t* total) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t b[8192];
    size_t n = fread(b, 1, sizeof b, f);
    size_t p = 0;
    if (n >= 10 && memcmp(b, "ID3", 3) == 0) {
        size_t len = ((size_t)(b[6] & 127) << 21) | ((size_t)(b[7] & 127) << 14) | ((size_t)(b[8] & 127) << 7) | (b[9] & 127);
        p = 10 + len + ((b[5] & 0x10) ? 10 : 0);
        if (p + 4096 > n) { // a long tag (cover art): read past it
            fseek(f, (long)p, SEEK_SET);
            n = fread(b, 1, sizeof b, f);
            p = 0;
        }
    }
    fclose(f);
    while (p + 4 < n && !(b[p] == 0xFF && (b[p + 1] & 0xE0) == 0xE0)) p++; // the first frame
    if (p + 200 > n) return false;
    int version = (b[p + 1] >> 3) & 3; // 3: MPEG-1, 2: MPEG-2, 0: MPEG-2.5
    int layer = (b[p + 1] >> 1) & 3;   // 1: layer III
    int mono = ((b[p + 3] >> 6) & 3) == 3;
    if (layer != 1 || version == 1) return false;
    int side = version == 3 ? (mono ? 17 : 32) : (mono ? 9 : 17);
    size_t x = p + 4 + (size_t)side;
    if (x + 120 > n || !(memcmp(b + x, "Xing", 4) == 0 || memcmp(b + x, "Info", 4) == 0)) return false;
    uint32_t flags = (uint32_t)b[x + 4] << 24 | (uint32_t)b[x + 5] << 16 | (uint32_t)b[x + 6] << 8 | b[x + 7];
    size_t q = x + 8;
    uint32_t frames = 0;
    if (flags & 1) {
        frames = (uint32_t)b[q] << 24 | (uint32_t)b[q + 1] << 16 | (uint32_t)b[q + 2] << 8 | b[q + 3];
        q += 4;
    }
    if (flags & 2) q += 4;
    if (flags & 4) q += 100;
    if (flags & 8) q += 4;
    if (q + 24 > n || !frames) return false;
    // the LAME extension: 9 bytes of version, then 12 bits of delay and 12 of padding at +21
    int delay = (b[q + 21] << 4) | (b[q + 22] >> 4), padding = ((b[q + 22] & 15) << 8) | b[q + 23];
    int spf = version == 3 ? 1152 : 576;
    *skip = spf + delay + 1;
    *total = (int64_t)frames * spf - delay - padding;
    return *total > 0 && delay < 4096 && padding < 4096 + spf;
}


// Ogg: the pages' CRCs checked here first. Media Foundation's Ogg source resyncs byte by byte through damaged data and
// takes seconds on a broken file; it gets the valid pages only (a file with none is refused at once).
static uint32_t g_ogg_crc[256];
static void ogg_crc_init(void) {
    if (g_ogg_crc[1]) return;
    for (uint32_t i = 0; i < 256; i++) {
        uint32_t r = i << 24;
        for (int k = 0; k < 8; k++) r = r & 0x80000000u ? (r << 1) ^ 0x04c11db7u : r << 1;
        g_ogg_crc[i] = r;
    }
}
// The bytes of the leading run of valid pages (0: not one).
static size_t ogg_valid_prefix(const uint8_t* d, size_t n) {
    ogg_crc_init();
    size_t at = 0;
    while (at + 27 <= n) {
        const uint8_t* p = d + at;
        if (memcmp(p, "OggS", 4) != 0 || p[4] != 0) break;
        int nseg = p[26];
        if (at + 27 + (size_t)nseg > n) break;
        size_t body = 0;
        for (int s = 0; s < nseg; s++) body += p[27 + s];
        size_t len = 27 + (size_t)nseg + body;
        if (at + len > n) break;
        uint32_t want = (uint32_t)p[22] | (uint32_t)p[23] << 8 | (uint32_t)p[24] << 16 | (uint32_t)p[25] << 24, crc = 0;
        for (size_t i = 0; i < len; i++) {
            uint8_t b = (i >= 22 && i < 26) ? 0 : p[i];
            crc = (crc << 8) ^ g_ogg_crc[((crc >> 24) & 0xff) ^ b];
        }
        if (crc != want) break;
        at += len;
    }
    return at;
}
static bool is_ogg_file(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    uint8_t m[4] = { 0 };
    size_t r = fread(m, 1, 4, f);
    fclose(f);
    return r == 4 && memcmp(m, "OggS", 4) == 0;
}
static uint8_t* read_all(const char* path, size_t* n) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long len = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = len > 0 ? malloc((size_t)len) : NULL;
    if (d && fread(d, 1, (size_t)len, f) != (size_t)len) free(d), d = NULL;
    fclose(f);
    *n = d ? (size_t)len : 0;
    return d;
}
bool audio_decode_mf(const char* path, AudioPcm* out, char* err, size_t err_cap) {
    memset(out, 0, sizeof *out);
    char packed[PACKFILE_PATH_LEN]; // a packed sound (#159): its copy in the cache
    if (packfile_redirect(path, packed, sizeof packed)) path = packed;
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) {
        set_err(err, err_cap, N_("Nome de arquivo inválido"));
        return false;
    }
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool co_init = SUCCEEDED(co);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (co_init) CoUninitialize();
        set_err(err, err_cap, N_("Media Foundation indisponível"));
        return false;
    }
    IMFSourceReader* rd = NULL;
    IMFMediaType* want = NULL;
    IMFMediaType* got = NULL;
    bool ok = false;
    float* data = NULL;
    int64_t frames = 0, cap = 0;
    UINT32 channels = 0, rate = 0;
    HRESULT hr;
    IMFByteStream* bs = NULL;
    uint8_t* bytes = NULL;
    if (is_ogg_file(path)) {
        size_t n = 0;
        bytes = read_all(path, &n);
        size_t valid = bytes ? ogg_valid_prefix(bytes, n) : 0;
        if (!valid) {
            set_err(err, err_cap, N_("Arquivo Ogg danificado"));
            goto done;
        }
        if (valid < n) { // damaged after the valid pages: those only, from memory
            IStream* st = SHCreateMemStream(bytes, (UINT)valid);
            if (st) {
                if (SUCCEEDED(MFCreateMFByteStreamOnStream(st, &bs))) {
                    IMFAttributes* at = NULL;
                    if (SUCCEEDED(IMFByteStream_QueryInterface(bs, &IID_IMFAttributes, (void**)&at))) {
                        IMFAttributes_SetString(at, &MF_BYTESTREAM_CONTENT_TYPE, L"audio/ogg");
                        IMFAttributes_Release(at);
                    }
                }
                IStream_Release(st);
            }
        }
    }
    hr = bs ? MFCreateSourceReaderFromByteStream(bs, NULL, &rd) : MFCreateSourceReaderFromURL(wpath, NULL, &rd);
    if (FAILED(hr)) {
        set_err(err, err_cap, N_("Formato não suportado (para Ogg, instale as Extensões de Mídia da Web)"));
        goto done;
    }
    IMFSourceReader_SetStreamSelection(rd, (DWORD)MF_SOURCE_READER_ALL_STREAMS, FALSE);
    if (FAILED(IMFSourceReader_SetStreamSelection(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, TRUE))) {
        set_err(err, err_cap, N_("O arquivo não tem áudio"));
        goto done;
    }
    MFCreateMediaType(&want);
    IMFMediaType_SetGUID(want, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
    IMFMediaType_SetGUID(want, &MF_MT_SUBTYPE, &MFAudioFormat_Float);
    hr = IMFSourceReader_SetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, NULL, want);
    if (FAILED(hr)) {
        set_err(err, err_cap, N_("Sem decodificador para esse áudio"));
        goto done;
    }
    if (FAILED(IMFSourceReader_GetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, &got))) goto done;
    IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_NUM_CHANNELS, &channels);
    IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
    UINT32 bits = 32;
    IMFMediaType_GetUINT32(got, &MF_MT_AUDIO_BITS_PER_SAMPLE, &bits);
    GUID sub = { 0 };
    IMFMediaType_GetGUID(got, &MF_MT_SUBTYPE, &sub);
    if (channels < 1 || channels > 32 || rate < 1000 || bits != 32 || !IsEqualGUID(&sub, &MFAudioFormat_Float)) {
        set_err(err, err_cap, N_("Formato decodificado não suportado"));
        goto done;
    }
    // codec name from the native type
    IMFMediaType* native = NULL;
    snprintf(out->codec, sizeof out->codec, "%s", "Media Foundation");
    if (SUCCEEDED(IMFSourceReader_GetNativeMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &native))) {
        GUID ns = { 0 };
        IMFMediaType_GetGUID(native, &MF_MT_SUBTYPE, &ns);
        if (IsEqualGUID(&ns, &MFAudioFormat_MP3)) snprintf(out->codec, sizeof out->codec, "MP3");
        else if (IsEqualGUID(&ns, &MFAudioFormat_AAC)) snprintf(out->codec, sizeof out->codec, "AAC");
        else if (IsEqualGUID(&ns, &MFAudioFormat_WMAudioV8) || IsEqualGUID(&ns, &MFAudioFormat_WMAudioV9))
            snprintf(out->codec, sizeof out->codec, "WMA");
        else if (IsEqualGUID(&ns, &MFAudioFormat_FLAC)) snprintf(out->codec, sizeof out->codec, "FLAC");
        else if (IsEqualGUID(&ns, &MFAudioFormat_ALAC)) snprintf(out->codec, sizeof out->codec, "ALAC");
        else if (IsEqualGUID(&ns, &MFAudioFormat_PCM)) snprintf(out->codec, sizeof out->codec, "PCM");
        else if (IsEqualGUID(&ns, &MFAudioFormat_Opus)) snprintf(out->codec, sizeof out->codec, "Opus");
        else if (ns.Data1 == 0x6771 /* Vorbis 3+ */ || ns.Data1 == 0x674F || ns.Data1 == 0x6750 || ns.Data1 == 0x6751)
            snprintf(out->codec, sizeof out->codec, "Vorbis");
        IMFMediaType_Release(native);
    }
    for (;;) {
        DWORD flags = 0, stream = 0;
        LONGLONG ts = 0;
        IMFSample* sample = NULL;
        hr = IMFSourceReader_ReadSample(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &stream, &flags, &ts, &sample);
        if (FAILED(hr)) break;
        if (sample) {
            IMFMediaBuffer* buf = NULL;
            if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &buf))) {
                BYTE* p = NULL;
                DWORD len = 0;
                if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &p, NULL, &len))) {
                    int64_t n = (int64_t)(len / (sizeof(float) * channels));
                    if (frames + n > cap) {
                        int64_t nc = (frames + n) * 2 + 4096;
                        float* nd = realloc(data, (size_t)nc * channels * sizeof(float));
                        if (nd) {
                            data = nd;
                            cap = nc;
                        } else {
                            n = 0;
                        }
                    }
                    if (n) memcpy(data + frames * channels, p, (size_t)n * channels * sizeof(float));
                    frames += n;
                    IMFMediaBuffer_Unlock(buf);
                }
                IMFMediaBuffer_Release(buf);
            }
            IMFSample_Release(sample);
        }
        if (flags & MF_SOURCE_READERF_ENDOFSTREAM) break;
        if (flags & MF_SOURCE_READERF_ERROR) break;
    }
    int64_t skip = 0, total = 0;
    if (frames > 0 && strcmp(out->codec, "MP3") == 0 && mp3_gapless(path, &skip, &total) && skip < frames) {
        if (total > frames - skip) total = frames - skip;
        memmove(data, data + skip * channels, (size_t)total * channels * sizeof(float));
        frames = total;
    }
    if (frames > 0) {
        out->data = data;
        out->frames = frames;
        out->channels = (int)channels;
        out->rate = (int)rate;
        data = NULL;
        ok = true;
    } else {
        set_err(err, err_cap, N_("O áudio está vazio"));
    }
done:
    free(data);
    free(bytes);
    if (bs) IMFByteStream_Release(bs);
    if (got) IMFMediaType_Release(got);
    if (want) IMFMediaType_Release(want);
    if (rd) IMFSourceReader_Release(rd);
    MFShutdown();
    if (co_init) CoUninitialize();
    return ok;
}
// The file has an audio stream Media Foundation can read (a movie's sound: the video editor adds it as a strip).
bool audio_file_has_audio(const char* path) {
    char packed[PACKFILE_PATH_LEN];
    if (packfile_redirect(path, packed, sizeof packed)) path = packed;
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) return false;
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    bool co_init = SUCCEEDED(co);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (co_init) CoUninitialize();
        return false;
    }
    IMFSourceReader* rd = NULL;
    IMFMediaType* mt = NULL;
    bool has = SUCCEEDED(MFCreateSourceReaderFromURL(wpath, NULL, &rd)) &&
               SUCCEEDED(IMFSourceReader_GetNativeMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, &mt));
    if (mt) IMFMediaType_Release(mt);
    if (rd) IMFSourceReader_Release(rd);
    MFShutdown();
    if (co_init) CoUninitialize();
    return has;
}

#else
bool audio_file_has_audio(const char* path) {
    (void)path;
    return false;
}

bool audio_decode_mf(const char* path, AudioPcm* out, char* err, size_t err_cap) {
    (void)path;
    memset(out, 0, sizeof *out);
    if (err && err_cap) snprintf(err, err_cap, "%s", N_("Media Foundation indisponível"));
    return false;
}
#endif

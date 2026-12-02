// Video writers (videoout.h): Media Foundation's Sink Writer (MP4 H.264/H.265), our AVI writer (MJPEG, PNG,
// uncompressed) and an ffmpeg.exe in the PATH for the rest.
#include "videoout.h"
#include "i18n.h"
#include "platform.h"
#include <math.h>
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
#include <codecapi.h>
#include <strmif.h>
#endif

// --- Names ---------------------------------------------------------------------------------------------------------
static const char* const CONTAINER_IDS[VID_CONTAINER_COUNT] = { "MPEG4", "MKV", "WEBM", "AVI", "QUICKTIME", "OGG" };
static const char* const CONTAINER_LABELS[VID_CONTAINER_COUNT] = { N_("MPEG-4"), N_("Matroska"), N_("WebM"),
                                                                   N_("AVI"), N_("QuickTime"), N_("Ogg") };
static const char* const CONTAINER_EXT[VID_CONTAINER_COUNT] = { ".mp4", ".mkv", ".webm", ".avi", ".mov", ".ogv" };
static const char* const CODEC_IDS[VCODEC_COUNT] = { "H264",  "H265",   "AV1",     "WEBM",  "MPEG4",
                                                     "PNG",   "FFV1",   "PRORES",  "DNXHD", "HUFFYUV",
                                                     "QTRLE", "THEORA", "MJPEG",   "RAW" };
static const char* const CODEC_LABELS[VCODEC_COUNT] = {
    N_("H.264"),   N_("H.265 / HEVC"), N_("AV1"),        N_("WebM / VP9"),  N_("MPEG-4 (divx)"),
    N_("PNG"),     N_("FFmpeg video codec #1"), N_("ProRes"), N_("DNxHD"),  N_("HuffYUV"),
    N_("QuickTime Animation"), N_("Theora"), N_("Motion JPEG"), N_("Sem compressão"),
};
static const char* const QUALITY_IDS[VQ_COUNT] = { "NONE", "LOSSLESS", "PERC_LOSSLESS", "HIGH",
                                                   "MEDIUM", "LOW", "VERYLOW", "LOWEST" };
static const char* const QUALITY_LABELS[VQ_COUNT] = { N_("Taxa de bits constante"), N_("Sem perdas"),
                                                      N_("Sem perdas perceptíveis"), N_("Alta qualidade"),
                                                      N_("Qualidade média"), N_("Baixa qualidade"),
                                                      N_("Qualidade muito baixa"), N_("Qualidade mínima") };
static const int QUALITY_CRF[VQ_COUNT] = { 23, 0, 17, 20, 23, 26, 29, 32 }; // Blender's ffmpeg CRF values

const char* video_container_id(int c) { return c >= 0 && c < VID_CONTAINER_COUNT ? CONTAINER_IDS[c] : "MPEG4"; }
const char* video_container_label(int c) {
    return c >= 0 && c < VID_CONTAINER_COUNT ? CONTAINER_LABELS[c] : CONTAINER_LABELS[0];
}
const char* video_extension(int c) { return c >= 0 && c < VID_CONTAINER_COUNT ? CONTAINER_EXT[c] : ".mp4"; }
int video_container_from_id(const char* id) {
    for (int i = 0; i < VID_CONTAINER_COUNT; i++)
        if (strcmp(id, CONTAINER_IDS[i]) == 0) return i;
    return -1;
}
const char* video_codec_id(int c) { return c >= 0 && c < VCODEC_COUNT ? CODEC_IDS[c] : "H264"; }
const char* video_codec_label(int c) { return c >= 0 && c < VCODEC_COUNT ? CODEC_LABELS[c] : CODEC_LABELS[0]; }
int video_codec_from_id(const char* id) {
    for (int i = 0; i < VCODEC_COUNT; i++)
        if (strcmp(id, CODEC_IDS[i]) == 0) return i;
    return -1;
}
const char* video_quality_id(int q) { return q >= 0 && q < VQ_COUNT ? QUALITY_IDS[q] : "MEDIUM"; }
const char* video_quality_label(int q) { return q >= 0 && q < VQ_COUNT ? QUALITY_LABELS[q] : QUALITY_LABELS[4]; }
int video_quality_from_id(const char* id) {
    for (int i = 0; i < VQ_COUNT; i++)
        if (strcmp(id, QUALITY_IDS[i]) == 0) return i;
    return -1;
}

static const char* const ACODEC_IDS[ACODEC_COUNT] = { "NONE", "AAC", "AC3", "FLAC", "MP2", "MP3", "OPUS", "PCM", "VORBIS" };
static const char* const ACODEC_LABELS[ACODEC_COUNT] = { N_("Sem áudio"), N_("AAC"), N_("AC3"), N_("FLAC"), N_("MP2"),
                                                         N_("MP3"), N_("Opus"), N_("PCM"), N_("Vorbis") };
static const char* const ACODEC_FFMPEG[ACODEC_COUNT] = { "", "aac", "ac3", "flac", "mp2", "libmp3lame", "libopus", "pcm_s16le",
                                                         "libvorbis" };
const char* audio_codec_id(int c) { return c >= 0 && c < ACODEC_COUNT ? ACODEC_IDS[c] : "NONE"; }
const char* audio_codec_label(int c) { return c >= 0 && c < ACODEC_COUNT ? ACODEC_LABELS[c] : ACODEC_LABELS[0]; }
int audio_codec_from_id(const char* id) {
    for (int i = 0; i < ACODEC_COUNT; i++)
        if (strcmp(id, ACODEC_IDS[i]) == 0) return i;
    return -1;
}

bool video_codec_in_container(int container, int codec) {
    switch (container) {
    case VID_MPEG4: return codec == VCODEC_H264 || codec == VCODEC_H265 || codec == VCODEC_AV1 || codec == VCODEC_MPEG4;
    case VID_WEBM: return codec == VCODEC_VP9 || codec == VCODEC_AV1;
    case VID_OGG: return codec == VCODEC_THEORA;
    case VID_AVI:
        return codec == VCODEC_MJPEG || codec == VCODEC_PNG || codec == VCODEC_RAW || codec == VCODEC_H264 ||
               codec == VCODEC_MPEG4 || codec == VCODEC_FFV1 || codec == VCODEC_HUFFYUV || codec == VCODEC_DNXHD;
    case VID_QUICKTIME:
        return codec == VCODEC_H264 || codec == VCODEC_H265 || codec == VCODEC_PRORES || codec == VCODEC_PNG ||
               codec == VCODEC_QTRLE || codec == VCODEC_DNXHD || codec == VCODEC_MJPEG || codec == VCODEC_MPEG4;
    case VID_MKV: return codec != VCODEC_QTRLE && codec != VCODEC_RAW && codec >= 0 && codec < VCODEC_COUNT;
    default: return false;
    }
}

const char* video_ffmpeg_path(void) {
    static char path[1024];
    static int state; // 0 not looked, 1 looked
    if (state) return path;
    state = 1;
    path[0] = '\0';
#ifdef _WIN32
    wchar_t buf[1024];
    if (SearchPathW(NULL, L"ffmpeg.exe", NULL, 1024, buf, NULL) > 0)
        WideCharToMultiByte(CP_UTF8, 0, buf, -1, path, (int)sizeof path, NULL, NULL);
#endif
    return path;
}

VideoPlatform video_platform(void) {
#if defined(_WIN32)
    return VPLAT_WINDOWS;
#elif defined(__ANDROID__)
    return VPLAT_ANDROID;
#else
    return VPLAT_OTHER;
#endif
}

VideoBackend video_backend_on(VideoPlatform platform, bool have_ffmpeg, int container, int codec, const char** why) {
    if (why) *why = NULL;
    if (!video_codec_in_container(container, codec)) {
        if (why) *why = N_("Esse codec não cabe nesse contêiner");
        return VBACK_NONE;
    }
    if (platform == VPLAT_WINDOWS && container == VID_MPEG4 && (codec == VCODEC_H264 || codec == VCODEC_H265)) return VBACK_MF;
    if (container == VID_AVI && (codec == VCODEC_MJPEG || codec == VCODEC_PNG || codec == VCODEC_RAW)) return VBACK_AVI;
    if (have_ffmpeg) return VBACK_FFMPEG;
    if (why && platform == VPLAT_ANDROID) *why = N_("O Android não grava este formato: use o contêiner AVI com Motion JPEG");
    else if (why) *why = N_("Precisa do ffmpeg.exe no PATH (MP4 H.264/H.265 e AVI MJPEG/PNG funcionam sem ele)");
    return VBACK_NONE;
}

VideoBackend video_backend(int container, int codec, const char** why) {
    return video_backend_on(video_platform(), video_ffmpeg_path()[0] != 0, container, codec, why);
}

int video_audio_codec_used(const OutputSettings* o) {
    int c = o->audio_codec;
    if (c <= ACODEC_NONE || c >= ACODEC_COUNT) return ACODEC_NONE;
    VideoBackend be = video_backend(o->video_container, o->video_codec, NULL);
    if (be == VBACK_MF) return ACODEC_AAC;  // the Sink Writer's MP4: AAC
    if (be == VBACK_AVI) return ACODEC_PCM; // our AVI: 16-bit PCM
    if (be != VBACK_FFMPEG) return ACODEC_NONE;
    switch (o->video_container) { // what each container takes (ffmpeg's muxers)
    case VID_WEBM: return c == ACODEC_OPUS || c == ACODEC_VORBIS ? c : ACODEC_OPUS;
    case VID_OGG: return c == ACODEC_VORBIS || c == ACODEC_OPUS || c == ACODEC_FLAC ? c : ACODEC_VORBIS;
    case VID_MPEG4: return c == ACODEC_FLAC || c == ACODEC_PCM || c == ACODEC_VORBIS ? ACODEC_AAC : c;
    case VID_AVI: return c == ACODEC_OPUS || c == ACODEC_VORBIS || c == ACODEC_FLAC ? ACODEC_PCM : c;
    default: return c; // Matroska and QuickTime take them all
    }
}

int video_audio_rate_used(const OutputSettings* o) {
    int r = o->audio_mixrate >= 8000 ? o->audio_mixrate : 48000;
    int c = video_audio_codec_used(o);
    if (c == ACODEC_AAC && video_backend(o->video_container, o->video_codec, NULL) == VBACK_MF) return r == 44100 ? 44100 : 48000;
    if (c == ACODEC_OPUS) return 48000;
    return r;
}

// --- Writer state --------------------------------------------------------------------------------------------------
struct VideoWriter {
    VideoBackend backend;
    OutputSettings o;
    int w, h;           // frame size of the file (even for 4:2:0)
    int src_w, src_h;   // size of the frames handed in
    int frames;
    uint32_t fps_num, fps_den;
    // AVI
    FILE* f;
    int64_t movi_pos;   // offset of the 'movi' fourcc
    int64_t avih_frames_pos, strh_len_pos, riff_size_pos, movi_size_pos;
    uint32_t* idx;      // stream (0 video, 1 audio), offset, size per chunk
    int idx_count, idx_cap;
    uint32_t max_chunk;
    int64_t a_strh_len_pos;
    // the audio track: 16-bit samples after each frame (VideoAudio, copied)
    bool has_audio;
    int16_t* audio;
    int64_t audio_frames, audio_written;
    int audio_rate, audio_ch, audio_codec;
    // ffmpeg
#ifdef _WIN32
    HANDLE proc, pipe_in;
    wchar_t log_path[MAX_PATH];
    wchar_t wav_path[MAX_PATH]; // the sound for ffmpeg.exe (a temporary WAV)
    // Media Foundation
    IMFSinkWriter* mf;
    DWORD mf_stream, mf_astream;
    bool mf_started, com_init;
#endif
    uint8_t* scratch;
};

static void set_err(char* err, size_t cap, const char* msg) {
    if (err && cap) snprintf(err, cap, "%s", msg);
}

static void fps_ratio(double fps, uint32_t* num, uint32_t* den) {
    double r = floor(fps + 0.5);
    if (fabs(fps - r) < 1e-4) {
        *num = (uint32_t)r;
        *den = 1;
    } else if (fabs(fps * 1.001 - floor(fps * 1.001 + 0.5)) < 1e-3) { // 23.976, 29.97, 59.94
        *num = (uint32_t)floor(fps * 1.001 + 0.5) * 1000;
        *den = 1001;
    } else {
        *num = (uint32_t)floor(fps * 1000.0 + 0.5);
        *den = 1000;
    }
    if (*num == 0) *num = 24;
}

// --- Frame conversions ---------------------------------------------------------------------------------------------
// RGBA top row first -> NV12 BT.709 limited range (frame w x h, the source padded by repeating its last row/column)
static void rgba_to_nv12(const VideoWriter* v, const uint8_t* rgba, uint8_t* nv12) {
    int w = v->w, h = v->h, sw = v->src_w, sh = v->src_h;
    uint8_t* yp = nv12;
    uint8_t* uvp = nv12 + (size_t)w * h;
    for (int y = 0; y < h; y++) {
        const uint8_t* row = rgba + (size_t)(y < sh ? y : sh - 1) * sw * 4;
        for (int x = 0; x < w; x++) {
            const uint8_t* p = row + (x < sw ? x : sw - 1) * 4;
            float Y = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
            yp[(size_t)y * w + x] = (uint8_t)(16.0f + Y * (219.0f / 255.0f) + 0.5f);
        }
    }
    for (int y = 0; y < h; y += 2)
        for (int x = 0; x < w; x += 2) {
            float cb = 0, cr = 0;
            for (int dy = 0; dy < 2; dy++)
                for (int dx = 0; dx < 2; dx++) {
                    int sy = y + dy < sh ? y + dy : sh - 1, sx = x + dx < sw ? x + dx : sw - 1;
                    const uint8_t* p = rgba + ((size_t)sy * sw + sx) * 4;
                    float Y = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
                    cb += (p[2] - Y) / 1.8556f;
                    cr += (p[0] - Y) / 1.5748f;
                }
            uint8_t* uv = uvp + (size_t)(y / 2) * w + x;
            float u = 128.0f + cb * 0.25f * (224.0f / 255.0f), vv = 128.0f + cr * 0.25f * (224.0f / 255.0f);
            uv[0] = (uint8_t)(u < 0 ? 0 : u > 255 ? 255 : u + 0.5f);
            uv[1] = (uint8_t)(vv < 0 ? 0 : vv > 255 ? 255 : vv + 0.5f);
        }
}

static void rgba_to_rgb(const VideoWriter* v, const uint8_t* rgba, uint8_t* rgb) {
    for (int y = 0; y < v->h; y++) {
        const uint8_t* row = rgba + (size_t)(y < v->src_h ? y : v->src_h - 1) * v->src_w * 4;
        for (int x = 0; x < v->w; x++) {
            const uint8_t* p = row + (x < v->src_w ? x : v->src_w - 1) * 4;
            uint8_t* d = rgb + ((size_t)y * v->w + x) * 3;
            d[0] = p[0];
            d[1] = p[1];
            d[2] = p[2];
        }
    }
}

// --- AVI -----------------------------------------------------------------------------------------------------------
static void w32(FILE* f, uint32_t v) {
    uint8_t c[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
    fwrite(c, 1, 4, f);
}
static void w16(FILE* f, int v) {
    uint8_t c[2] = { (uint8_t)v, (uint8_t)(v >> 8) };
    fwrite(c, 1, 2, f);
}
static void wcc(FILE* f, const char* cc) { fwrite(cc, 1, 4, f); }
static int64_t ftell64(FILE* f) { return _ftelli64(f); }
static void patch32(FILE* f, int64_t at, uint32_t v) {
    int64_t cur = ftell64(f);
    _fseeki64(f, at, SEEK_SET);
    w32(f, v);
    _fseeki64(f, cur, SEEK_SET);
}

static const char* avi_fourcc(int codec) { return codec == VCODEC_MJPEG ? "MJPG" : codec == VCODEC_PNG ? "MPNG" : "DIB "; }

static bool avi_begin(VideoWriter* v) {
    FILE* f = v->f;
    bool raw = v->o.video_codec == VCODEC_RAW;
    wcc(f, "RIFF");
    v->riff_size_pos = ftell64(f);
    w32(f, 0);
    wcc(f, "AVI ");
    wcc(f, "LIST");
    // the audio stream's list: strl, strh (56) and strf (a WAVEFORMATEX of 18 bytes)
    uint32_t audio_list = v->has_audio ? 8 + 4 + 8 + 56 + 8 + 18 : 0;
    w32(f, 4 + 8 + 56 + 8 + 4 + 8 + 56 + 8 + 40 + audio_list);
    wcc(f, "hdrl");
    wcc(f, "avih");
    w32(f, 56);
    w32(f, (uint32_t)(1000000.0 * v->fps_den / v->fps_num + 0.5)); // microseconds per frame
    w32(f, 0);                                                      // max bytes per second
    w32(f, 0);
    w32(f, 0x10); // AVIF_HASINDEX
    v->avih_frames_pos = ftell64(f);
    w32(f, 0); // total frames
    w32(f, 0);
    w32(f, v->has_audio ? 2 : 1); // streams
    w32(f, (uint32_t)v->w * v->h * 3);
    w32(f, (uint32_t)v->w);
    w32(f, (uint32_t)v->h);
    for (int i = 0; i < 4; i++) w32(f, 0);
    wcc(f, "LIST");
    w32(f, 4 + 8 + 56 + 8 + 40);
    wcc(f, "strl");
    wcc(f, "strh");
    w32(f, 56);
    wcc(f, "vids");
    wcc(f, avi_fourcc(v->o.video_codec));
    w32(f, 0); // flags
    w16(f, 0); // priority
    w16(f, 0); // language
    w32(f, 0); // initial frames
    w32(f, v->fps_den); // scale
    w32(f, v->fps_num); // rate
    w32(f, 0);          // start
    v->strh_len_pos = ftell64(f);
    w32(f, 0); // length
    w32(f, (uint32_t)v->w * v->h * 3);
    w32(f, 0xFFFFFFFF); // quality
    w32(f, 0);          // sample size
    w16(f, 0);
    w16(f, 0);
    w16(f, v->w);
    w16(f, v->h);
    wcc(f, "strf");
    w32(f, 40);
    w32(f, 40);
    w32(f, (uint32_t)v->w);
    w32(f, (uint32_t)v->h);
    w16(f, 1);
    w16(f, 24);
    wcc(f, raw ? "\0\0\0\0" : avi_fourcc(v->o.video_codec));
    w32(f, (uint32_t)(((v->w * 3 + 3) & ~3) * v->h));
    w32(f, 0);
    w32(f, 0);
    w32(f, 0);
    w32(f, 0);
    if (v->has_audio) { // 16-bit PCM
        int ba = v->audio_ch * 2;
        wcc(f, "LIST");
        w32(f, 4 + 8 + 56 + 8 + 18);
        wcc(f, "strl");
        wcc(f, "strh");
        w32(f, 56);
        wcc(f, "auds");
        w32(f, 0); // handler
        w32(f, 0); // flags
        w16(f, 0);
        w16(f, 0);
        w32(f, 0);          // initial frames
        w32(f, (uint32_t)ba); // scale: a sample frame
        w32(f, (uint32_t)(v->audio_rate * ba)); // rate: bytes per second
        w32(f, 0);          // start
        v->a_strh_len_pos = ftell64(f);
        w32(f, 0);          // length (sample frames)
        w32(f, (uint32_t)(v->audio_rate * ba)); // suggested buffer
        w32(f, 0xFFFFFFFF); // quality
        w32(f, (uint32_t)ba); // sample size
        for (int i = 0; i < 4; i++) w16(f, 0);
        wcc(f, "strf");
        w32(f, 18);
        w16(f, 1); // WAVE_FORMAT_PCM
        w16(f, v->audio_ch);
        w32(f, (uint32_t)v->audio_rate);
        w32(f, (uint32_t)(v->audio_rate * ba));
        w16(f, ba);
        w16(f, 16);
        w16(f, 0); // cbSize
    }
    wcc(f, "LIST");
    v->movi_size_pos = ftell64(f);
    w32(f, 0);
    v->movi_pos = ftell64(f);
    wcc(f, "movi");
    return !ferror(f);
}

// One chunk of the index (stream 0 video, 1 audio)
static bool avi_index(VideoWriter* v, int stream, int64_t at, uint32_t len) {
    if (v->idx_count >= v->idx_cap) {
        int cap2 = v->idx_cap ? v->idx_cap * 2 : 512;
        uint32_t* ni = realloc(v->idx, (size_t)cap2 * 3 * sizeof(uint32_t));
        if (!ni) return false;
        v->idx = ni;
        v->idx_cap = cap2;
    }
    v->idx[v->idx_count * 3] = (uint32_t)stream;
    v->idx[v->idx_count * 3 + 1] = (uint32_t)(at - v->movi_pos);
    v->idx[v->idx_count * 3 + 2] = len;
    v->idx_count++;
    return true;
}

// The audio of the track up to sample frame `upto`, as one '01wb' chunk (after each video frame: interleaved)
static bool avi_audio(VideoWriter* v, int64_t upto) {
    if (!v->has_audio) return true;
    if (upto > v->audio_frames) upto = v->audio_frames;
    if (upto <= v->audio_written) return true;
    uint32_t len = (uint32_t)((upto - v->audio_written) * v->audio_ch * 2);
    int64_t at = ftell64(v->f);
    wcc(v->f, "01wb");
    w32(v->f, len);
    fwrite(v->audio + v->audio_written * v->audio_ch, 1, len, v->f); // little-endian 16-bit, as the file wants
    if (len & 1) fputc(0, v->f);
    v->audio_written = upto;
    if (len > v->max_chunk) v->max_chunk = len;
    return avi_index(v, 1, at, len) && !ferror(v->f);
}

static bool avi_frame(VideoWriter* v, const uint8_t* rgba, char* err, size_t cap) {
    bool raw = v->o.video_codec == VCODEC_RAW;
    uint8_t* data = NULL;
    size_t len = 0;
    uint8_t* rgb = v->scratch;
    rgba_to_rgb(v, rgba, rgb);
    if (raw) { // bottom row first, BGR, rows padded to 4 bytes
        size_t row = ((size_t)v->w * 3 + 3) & ~(size_t)3;
        len = row * v->h;
        data = calloc(len, 1);
        if (data)
            for (int y = 0; y < v->h; y++)
                for (int x = 0; x < v->w; x++) {
                    const uint8_t* s = rgb + ((size_t)(v->h - 1 - y) * v->w + x) * 3;
                    uint8_t* d = data + y * row + x * 3;
                    d[0] = s[2];
                    d[1] = s[1];
                    d[2] = s[0];
                }
    } else if (v->o.video_codec == VCODEC_MJPEG) {
        int q = QUALITY_CRF[v->o.video_quality];
        int quality = v->o.video_quality == VQ_NONE ? 90 : 100 - q * 2; // CRF 0 -> 100, 23 -> 54... like -q:v
        if (quality < 30) quality = 30;
        data = jpeg_encode(rgb, v->w, v->h, 3, quality, &len);
    } else {
        data = png_encode(rgb, v->w, v->h, 3, 8, 50, &len);
    }
    if (!data) {
        set_err(err, cap, N_("Memória insuficiente para o quadro do vídeo"));
        return false;
    }
    int64_t at = ftell64(v->f);
    if (at + (int64_t)len + 16 * (int64_t)(v->frames + 2) > 0xFFFFFFF0LL) {
        free(data);
        set_err(err, cap, N_("O AVI passou de 4 GB: use Motion JPEG ou o MP4"));
        return false;
    }
    wcc(v->f, raw ? "00db" : "00dc");
    w32(v->f, (uint32_t)len);
    fwrite(data, 1, len, v->f);
    if (len & 1) fputc(0, v->f);
    free(data);
    if (!avi_index(v, 0, at, (uint32_t)len)) {
        set_err(err, cap, N_("Memória insuficiente para o quadro do vídeo"));
        return false;
    }
    if (len > v->max_chunk) v->max_chunk = (uint32_t)len;
    if (ferror(v->f)) {
        set_err(err, cap, N_("Erro ao gravar o arquivo"));
        return false;
    }
    return true;
}

static bool avi_end(VideoWriter* v) {
    FILE* f = v->f;
    int64_t movi_end = ftell64(f);
    patch32(f, v->movi_size_pos, (uint32_t)(movi_end - v->movi_pos));
    wcc(f, "idx1");
    w32(f, (uint32_t)v->idx_count * 16);
    bool raw = v->o.video_codec == VCODEC_RAW;
    for (int i = 0; i < v->idx_count; i++) {
        wcc(f, v->idx[i * 3] ? "01wb" : raw ? "00db" : "00dc");
        w32(f, 0x10); // AVIIF_KEYFRAME
        w32(f, v->idx[i * 3 + 1]);
        w32(f, v->idx[i * 3 + 2]);
    }
    if (v->has_audio) patch32(f, v->a_strh_len_pos, (uint32_t)v->audio_written);
    int64_t end = ftell64(f);
    patch32(f, v->riff_size_pos, (uint32_t)(end - 8));
    patch32(f, v->avih_frames_pos, (uint32_t)v->frames);
    patch32(f, v->strh_len_pos, (uint32_t)v->frames);
    bool ok = !ferror(f);
    ok = fclose(f) == 0 && ok;
    v->f = NULL;
    return ok;
}

// --- ffmpeg.exe ----------------------------------------------------------------------------------------------------
#ifdef _WIN32
static void ffmpeg_codec_args(const OutputSettings* o, char* out, size_t cap) {
    int crf = QUALITY_CRF[o->video_quality];
    static const char* const PRESETS[3] = { "slow", "medium", "ultrafast" };
    const char* preset = PRESETS[o->video_speed >= 0 && o->video_speed < 3 ? o->video_speed : 1];
    char rate[96];
    if (o->video_quality == VQ_NONE) snprintf(rate, sizeof rate, "-b:v %dk", o->video_bitrate > 0 ? o->video_bitrate : 6000);
    else if (o->video_quality == VQ_LOSSLESS) snprintf(rate, sizeof rate, "-crf 0");
    else snprintf(rate, sizeof rate, "-crf %d", crf);
    const char* yuv = "-pix_fmt yuv420p -colorspace bt709 -color_primaries bt709 -color_trc iec61966-2-1 -color_range tv";
    switch (o->video_codec) {
    case VCODEC_H264: snprintf(out, cap, "-c:v libx264 %s -preset %s -g %d %s", rate, preset, o->video_gop, yuv); break;
    case VCODEC_H265: snprintf(out, cap, "-c:v libx265 %s -preset %s -g %d %s", rate, preset, o->video_gop, yuv); break;
    case VCODEC_AV1: snprintf(out, cap, "-c:v libaom-av1 %s -b:v 0 -cpu-used 6 -g %d %s", rate, o->video_gop, yuv); break;
    case VCODEC_VP9: snprintf(out, cap, "-c:v libvpx-vp9 %s -b:v 0 -g %d %s", rate, o->video_gop, yuv); break;
    case VCODEC_MPEG4: snprintf(out, cap, "-c:v mpeg4 -q:v %d -g %d %s", 2 + crf / 6, o->video_gop, yuv); break;
    case VCODEC_PNG: snprintf(out, cap, "-c:v png -pix_fmt rgb24"); break;
    case VCODEC_FFV1: snprintf(out, cap, "-c:v ffv1 -pix_fmt yuv444p"); break;
    case VCODEC_PRORES: snprintf(out, cap, "-c:v prores_ks -profile:v 0 -pix_fmt yuv422p10le"); break;
    case VCODEC_DNXHD: snprintf(out, cap, "-c:v dnxhd -profile:v dnxhr_hq -pix_fmt yuv422p"); break;
    case VCODEC_HUFFYUV: snprintf(out, cap, "-c:v huffyuv -pix_fmt yuv422p"); break;
    case VCODEC_QTRLE: snprintf(out, cap, "-c:v qtrle -pix_fmt rgb24"); break;
    case VCODEC_THEORA: snprintf(out, cap, "-c:v libtheora -q:v %d %s", 10 - crf / 4, yuv); break;
    case VCODEC_MJPEG: snprintf(out, cap, "-c:v mjpeg -q:v %d -pix_fmt yuvj420p", 2 + crf / 4); break;
    default: snprintf(out, cap, "-c:v rawvideo -pix_fmt bgr24"); break;
    }
}

static bool ffmpeg_begin(VideoWriter* v, const char* path, char* err, size_t cap) {
    char args[512], cmd[4096], ain[1200] = "", aargs[160] = "";
    ffmpeg_codec_args(&v->o, args, sizeof args);
    if (v->has_audio) { // the sound as a second input: a temporary 16-bit WAV
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        GetTempFileNameW(tmp, L"tla", 0, v->wav_path);
        FILE* wf = _wfopen(v->wav_path, L"wb");
        bool ok = wf != NULL;
        if (ok) {
            uint32_t bytes = (uint32_t)(v->audio_frames * v->audio_ch * 2);
            uint32_t rate = (uint32_t)v->audio_rate, br = (uint32_t)(v->audio_rate * v->audio_ch * 2), riff = 36 + bytes, sz = 16;
            uint16_t fmt = 1, ch = (uint16_t)v->audio_ch, ba = (uint16_t)(v->audio_ch * 2), bits = 16;
            uint8_t h[44];
            memcpy(h, "RIFF", 4);
            memcpy(h + 4, &riff, 4);
            memcpy(h + 8, "WAVEfmt ", 8);
            memcpy(h + 16, &sz, 4);
            memcpy(h + 20, &fmt, 2);
            memcpy(h + 22, &ch, 2);
            memcpy(h + 24, &rate, 4);
            memcpy(h + 28, &br, 4);
            memcpy(h + 32, &ba, 2);
            memcpy(h + 34, &bits, 2);
            memcpy(h + 36, "data", 4);
            memcpy(h + 40, &bytes, 4);
            size_t n = (size_t)(v->audio_frames * v->audio_ch);
            ok = fwrite(h, 1, 44, wf) == 44 && fwrite(v->audio, 2, n, wf) == n;
            ok = fclose(wf) == 0 && ok;
        }
        if (!ok) {
            set_err(err, cap, N_("Não foi possível gravar o som temporário"));
            return false;
        }
        char wav8[1024];
        WideCharToMultiByte(CP_UTF8, 0, v->wav_path, -1, wav8, sizeof wav8, NULL, NULL);
        snprintf(ain, sizeof ain, "-i \"%s\" ", wav8);
        int kb = v->o.audio_bitrate > 0 ? v->o.audio_bitrate : 192;
        if (v->audio_codec == ACODEC_PCM || v->audio_codec == ACODEC_FLAC)
            snprintf(aargs, sizeof aargs, "-map 0:v -map 1:a -c:a %s -shortest ", ACODEC_FFMPEG[v->audio_codec]);
        else
            snprintf(aargs, sizeof aargs, "-map 0:v -map 1:a -c:a %s -b:a %dk -shortest ", ACODEC_FFMPEG[v->audio_codec], kb);
    }
    snprintf(cmd, sizeof cmd,
             "\"%s\" -y -hide_banner -loglevel error -f rawvideo -pix_fmt rgb24 -s %dx%d -framerate %u/%u -i - %s%s %s"
             "-r %u/%u \"%s\"",
             video_ffmpeg_path(), v->w, v->h, v->fps_num, v->fps_den, ain, args, aargs, v->fps_num, v->fps_den, path);
    wchar_t wcmd[4096];
    if (!MultiByteToWideChar(CP_UTF8, 0, cmd, -1, wcmd, 4096)) return false;
    SECURITY_ATTRIBUTES sa = { sizeof sa, NULL, TRUE };
    HANDLE rd = NULL, wr = NULL;
    if (!CreatePipe(&rd, &wr, &sa, 1 << 20)) return false;
    SetHandleInformation(wr, HANDLE_FLAG_INHERIT, 0);
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    GetTempFileNameW(tmp, L"tlf", 0, v->log_path);
    HANDLE log = CreateFileW(v->log_path, GENERIC_WRITE, FILE_SHARE_READ, &sa, CREATE_ALWAYS, FILE_ATTRIBUTE_TEMPORARY, NULL);
    STARTUPINFOW si = { sizeof si };
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = rd;
    si.hStdOutput = log;
    si.hStdError = log;
    PROCESS_INFORMATION pi;
    BOOL ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    CloseHandle(rd);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (!ok) {
        CloseHandle(wr);
        set_err(err, cap, N_("Não foi possível iniciar o ffmpeg.exe"));
        return false;
    }
    CloseHandle(pi.hThread);
    v->proc = pi.hProcess;
    v->pipe_in = wr;
    return true;
}

static bool ffmpeg_frame(VideoWriter* v, const uint8_t* rgba, char* err, size_t cap) {
    rgba_to_rgb(v, rgba, v->scratch);
    size_t n = (size_t)v->w * v->h * 3, done = 0;
    while (done < n) {
        DWORD wrote = 0, chunk = (DWORD)(n - done > (1u << 24) ? (1u << 24) : n - done);
        if (!WriteFile(v->pipe_in, v->scratch + done, chunk, &wrote, NULL) || wrote == 0) {
            set_err(err, cap, N_("O ffmpeg.exe parou (veja o codec e o contêiner)"));
            return false;
        }
        done += wrote;
    }
    return true;
}

static bool ffmpeg_end(VideoWriter* v, char* err, size_t cap) {
    CloseHandle(v->pipe_in);
    v->pipe_in = NULL;
    WaitForSingleObject(v->proc, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(v->proc, &code);
    CloseHandle(v->proc);
    v->proc = NULL;
    if (code != 0 && err && cap) { // the last line ffmpeg printed
        FILE* f = _wfopen(v->log_path, L"rb");
        char buf[1024] = "";
        size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
        if (f) fclose(f);
        buf[n] = '\0';
        while (n && (buf[n - 1] == '\n' || buf[n - 1] == '\r')) buf[--n] = '\0';
        const char* last = strrchr(buf, '\n');
        snprintf(err, cap, "ffmpeg: %s", last ? last + 1 : buf[0] ? buf : "?");
    }
    DeleteFileW(v->log_path);
    if (v->wav_path[0]) DeleteFileW(v->wav_path);
    return code == 0;
}

// --- Media Foundation ----------------------------------------------------------------------------------------------
static const GUID g_guid_null = { 0 };
// codecapi.h only declares these (their definitions are in strmiids.lib)
static const GUID g_iid_codecapi = { 0x901db4c7, 0x31ce, 0x41a2, { 0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda } };
static const GUID g_gop_size = { 0x95f31b26, 0x95a4, 0x41aa, { 0x93, 0x03, 0x24, 0x6a, 0x7f, 0xc6, 0xee, 0xf1 } };
static const GUID g_quality_vs_speed = { 0x98332df8, 0x03cd, 0x476b, { 0x89, 0xfa, 0x3f, 0x9e, 0x44, 0x2d, 0xec, 0x9f } };

static uint32_t mf_bitrate(const VideoWriter* v) {
    static const double BPP[VQ_COUNT] = { 0, 1.0, 0.4, 0.25, 0.15, 0.09, 0.055, 0.035 }; // bits per pixel per frame
    if (v->o.video_quality == VQ_NONE) return (uint32_t)(v->o.video_bitrate > 0 ? v->o.video_bitrate : 6000) * 1000u;
    double fps = (double)v->fps_num / v->fps_den;
    double br = BPP[v->o.video_quality] * v->w * v->h * fps;
    if (br > 400e6) br = 400e6;
    if (br < 100e3) br = 100e3;
    return (uint32_t)br;
}

static bool mf_begin(VideoWriter* v, const char* path, char* err, size_t cap) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_APARTMENTTHREADED);
    v->com_init = SUCCEEDED(hr);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_FULL))) {
        set_err(err, cap, N_("Media Foundation indisponível neste Windows"));
        return false;
    }
    v->mf_started = true;
    wchar_t wpath[1024];
    if (!MultiByteToWideChar(CP_UTF8, 0, path, -1, wpath, 1024)) return false;
    IMFAttributes* attr = NULL;
    MFCreateAttributes(&attr, 2);
    IMFAttributes_SetUINT32(attr, &MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    IMFAttributes_SetGUID(attr, &MF_TRANSCODE_CONTAINERTYPE, &MFTranscodeContainerType_MPEG4);
    hr = MFCreateSinkWriterFromURL(wpath, NULL, attr, &v->mf);
    IMFAttributes_Release(attr);
    if (FAILED(hr)) {
        set_err(err, cap, N_("Não foi possível criar o arquivo"));
        return false;
    }
    bool hevc = v->o.video_codec == VCODEC_H265;
    IMFMediaType* out = NULL;
    MFCreateMediaType(&out);
    IMFMediaType_SetGUID(out, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(out, &MF_MT_SUBTYPE, hevc ? &MFVideoFormat_HEVC : &MFVideoFormat_H264);
    IMFMediaType_SetUINT32(out, &MF_MT_AVG_BITRATE, mf_bitrate(v));
    IMFMediaType_SetUINT32(out, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(out, &MF_MT_FRAME_SIZE, ((UINT64)v->w << 32) | (UINT32)v->h);
    IMFMediaType_SetUINT64(out, &MF_MT_FRAME_RATE, ((UINT64)(v->fps_num) << 32) | (UINT32)(v->fps_den));
    IMFMediaType_SetUINT64(out, &MF_MT_PIXEL_ASPECT_RATIO, ((UINT64)(1) << 32) | (UINT32)(1));
    if (!hevc) IMFMediaType_SetUINT32(out, &MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    IMFMediaType_SetUINT32(out, &MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    IMFMediaType_SetUINT32(out, &MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    IMFMediaType_SetUINT32(out, &MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    IMFMediaType_SetUINT32(out, &MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_sRGB);
    hr = IMFSinkWriter_AddStream(v->mf, out, &v->mf_stream);
    IMFMediaType_Release(out);
    if (FAILED(hr)) {
        set_err(err, cap, hevc ? N_("Codificador H.265 não instalado (instale as Extensões de Vídeo HEVC)")
                               : N_("Codificador H.264 do Windows indisponível"));
        return false;
    }
    IMFMediaType* in = NULL;
    MFCreateMediaType(&in);
    IMFMediaType_SetGUID(in, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
    IMFMediaType_SetGUID(in, &MF_MT_SUBTYPE, &MFVideoFormat_NV12);
    IMFMediaType_SetUINT32(in, &MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    IMFMediaType_SetUINT64(in, &MF_MT_FRAME_SIZE, ((UINT64)v->w << 32) | (UINT32)v->h);
    IMFMediaType_SetUINT64(in, &MF_MT_FRAME_RATE, ((UINT64)(v->fps_num) << 32) | (UINT32)(v->fps_den));
    IMFMediaType_SetUINT64(in, &MF_MT_PIXEL_ASPECT_RATIO, ((UINT64)(1) << 32) | (UINT32)(1));
    IMFMediaType_SetUINT32(in, &MF_MT_DEFAULT_STRIDE, (UINT32)v->w);
    IMFMediaType_SetUINT32(in, &MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
    IMFMediaType_SetUINT32(in, &MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709);
    IMFMediaType_SetUINT32(in, &MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709);
    IMFMediaType_SetUINT32(in, &MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_sRGB);
    hr = IMFSinkWriter_SetInputMediaType(v->mf, v->mf_stream, in, NULL);
    IMFMediaType_Release(in);
    if (FAILED(hr)) {
        set_err(err, cap, N_("O codificador recusou o formato dos quadros"));
        return false;
    }
    // encoder options: keyframe interval, quality vs speed (optional: not every encoder takes them)
    ICodecAPI* api = NULL;
    if (SUCCEEDED(IMFSinkWriter_GetServiceForStream(v->mf, v->mf_stream, &g_guid_null, &g_iid_codecapi, (void**)&api)) &&
        api) {
        VARIANT var;
        VariantInit(&var);
        var.vt = VT_UI4;
        var.ulVal = (ULONG)v->o.video_gop;
        ICodecAPI_SetValue(api, &g_gop_size, &var);
        var.ulVal = v->o.video_speed == VSPEED_BEST ? 100 : v->o.video_speed == VSPEED_REALTIME ? 0 : 50;
        ICodecAPI_SetValue(api, &g_quality_vs_speed, &var);
        ICodecAPI_Release(api);
    }
    if (v->has_audio) { // the sound: AAC (the system's encoder takes 16-bit PCM, 44.1 / 48 kHz, 96..192 kbit/s)
        static const UINT32 RATES[4] = { 12000, 16000, 20000, 24000 }; // the bytes per second the encoder knows
        int kb = v->o.audio_bitrate > 0 ? v->o.audio_bitrate : 192;
        UINT32 bps = RATES[3];
        for (int i = 0; i < 4; i++)
            if (RATES[i] * 8 / 1000 >= (UINT32)kb) {
                bps = RATES[i];
                break;
            }
        IMFMediaType* ao = NULL;
        MFCreateMediaType(&ao);
        IMFMediaType_SetGUID(ao, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
        IMFMediaType_SetGUID(ao, &MF_MT_SUBTYPE, &MFAudioFormat_AAC);
        IMFMediaType_SetUINT32(ao, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        IMFMediaType_SetUINT32(ao, &MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)v->audio_rate);
        IMFMediaType_SetUINT32(ao, &MF_MT_AUDIO_NUM_CHANNELS, (UINT32)v->audio_ch);
        IMFMediaType_SetUINT32(ao, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bps);
        IMFMediaType_SetUINT32(ao, &MF_MT_AAC_AUDIO_PROFILE_LEVEL_INDICATION, 0x29);
        hr = IMFSinkWriter_AddStream(v->mf, ao, &v->mf_astream);
        IMFMediaType_Release(ao);
        IMFMediaType* ai = NULL;
        MFCreateMediaType(&ai);
        IMFMediaType_SetGUID(ai, &MF_MT_MAJOR_TYPE, &MFMediaType_Audio);
        IMFMediaType_SetGUID(ai, &MF_MT_SUBTYPE, &MFAudioFormat_PCM);
        IMFMediaType_SetUINT32(ai, &MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        IMFMediaType_SetUINT32(ai, &MF_MT_AUDIO_SAMPLES_PER_SECOND, (UINT32)v->audio_rate);
        IMFMediaType_SetUINT32(ai, &MF_MT_AUDIO_NUM_CHANNELS, (UINT32)v->audio_ch);
        IMFMediaType_SetUINT32(ai, &MF_MT_AUDIO_BLOCK_ALIGNMENT, (UINT32)(v->audio_ch * 2));
        IMFMediaType_SetUINT32(ai, &MF_MT_AUDIO_AVG_BYTES_PER_SECOND, (UINT32)(v->audio_rate * v->audio_ch * 2));
        if (SUCCEEDED(hr)) hr = IMFSinkWriter_SetInputMediaType(v->mf, v->mf_astream, ai, NULL);
        IMFMediaType_Release(ai);
        if (FAILED(hr)) {
            set_err(err, cap, N_("O codificador AAC não aceitou o som (use 44100 ou 48000 Hz)"));
            return false;
        }
    }
    if (FAILED(IMFSinkWriter_BeginWriting(v->mf))) {
        set_err(err, cap, N_("O codificador não iniciou"));
        return false;
    }
    return true;
}

static bool mf_frame(VideoWriter* v, const uint8_t* rgba, char* err, size_t cap) {
    DWORD size = (DWORD)((size_t)v->w * v->h * 3 / 2);
    IMFMediaBuffer* buf = NULL;
    IMFSample* sample = NULL;
    BYTE* data = NULL;
    HRESULT hr = MFCreateMemoryBuffer(size, &buf);
    if (SUCCEEDED(hr)) hr = IMFMediaBuffer_Lock(buf, &data, NULL, NULL);
    if (SUCCEEDED(hr)) {
        rgba_to_nv12(v, rgba, data);
        IMFMediaBuffer_Unlock(buf);
        IMFMediaBuffer_SetCurrentLength(buf, size);
        hr = MFCreateSample(&sample);
    }
    if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(sample, buf);
    LONGLONG t0 = (LONGLONG)v->frames * 10000000LL * v->fps_den / v->fps_num;
    LONGLONG t1 = (LONGLONG)(v->frames + 1) * 10000000LL * v->fps_den / v->fps_num;
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleTime(sample, t0);
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleDuration(sample, t1 - t0);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_WriteSample(v->mf, v->mf_stream, sample);
    if (sample) IMFSample_Release(sample);
    if (buf) IMFMediaBuffer_Release(buf);
    if (FAILED(hr)) set_err(err, cap, N_("Erro ao codificar o quadro do vídeo"));
    return SUCCEEDED(hr);
}

// The track up to sample frame `upto` as 16-bit PCM samples (one per call: the encoder splits them into AAC frames)
static bool mf_audio(VideoWriter* v, int64_t upto) {
    if (!v->has_audio) return true;
    if (upto > v->audio_frames) upto = v->audio_frames;
    if (upto <= v->audio_written) return true;
    DWORD size = (DWORD)((upto - v->audio_written) * v->audio_ch * 2);
    IMFMediaBuffer* buf = NULL;
    IMFSample* sample = NULL;
    BYTE* data = NULL;
    HRESULT hr = MFCreateMemoryBuffer(size, &buf);
    if (SUCCEEDED(hr)) hr = IMFMediaBuffer_Lock(buf, &data, NULL, NULL);
    if (SUCCEEDED(hr)) {
        memcpy(data, v->audio + v->audio_written * v->audio_ch, size);
        IMFMediaBuffer_Unlock(buf);
        IMFMediaBuffer_SetCurrentLength(buf, size);
        hr = MFCreateSample(&sample);
    }
    if (SUCCEEDED(hr)) hr = IMFSample_AddBuffer(sample, buf);
    LONGLONG t0 = v->audio_written * 10000000LL / v->audio_rate, t1 = upto * 10000000LL / v->audio_rate;
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleTime(sample, t0);
    if (SUCCEEDED(hr)) hr = IMFSample_SetSampleDuration(sample, t1 - t0);
    if (SUCCEEDED(hr)) hr = IMFSinkWriter_WriteSample(v->mf, v->mf_astream, sample);
    if (sample) IMFSample_Release(sample);
    if (buf) IMFMediaBuffer_Release(buf);
    if (SUCCEEDED(hr)) v->audio_written = upto;
    return SUCCEEDED(hr);
}

static bool mf_end(VideoWriter* v) {
    bool ok = true;
    if (v->mf) {
        ok = SUCCEEDED(IMFSinkWriter_Finalize(v->mf));
        IMFSinkWriter_Release(v->mf);
        v->mf = NULL;
    }
    if (v->mf_started) MFShutdown();
    v->mf_started = false;
    if (v->com_init) CoUninitialize();
    v->com_init = false;
    return ok;
}
#endif

// --- API -----------------------------------------------------------------------------------------------------------
VideoWriter* video_open(const char* path, const OutputSettings* o, int w, int h, double fps, char* err, size_t cap) {
    return video_open_av(path, o, w, h, fps, NULL, err, cap);
}

VideoWriter* video_open_av(const char* path, const OutputSettings* o, int w, int h, double fps, const VideoAudio* audio,
                           char* err, size_t cap) {
    const char* why = NULL;
    VideoBackend be = video_backend(o->video_container, o->video_codec, &why);
    if (be == VBACK_NONE) {
        set_err(err, cap, why ? why : N_("Formato de vídeo indisponível"));
        return NULL;
    }
    if (w <= 0 || h <= 0) {
        set_err(err, cap, N_("Imagem vazia"));
        return NULL;
    }
    VideoWriter* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    v->backend = be;
    v->o = *o;
    output_settings_validate(&v->o);
    v->src_w = w;
    v->src_h = h;
    bool even = be == VBACK_MF || (be == VBACK_FFMPEG && o->video_codec != VCODEC_PNG && o->video_codec != VCODEC_QTRLE &&
                                   o->video_codec != VCODEC_FFV1 && o->video_codec != VCODEC_RAW);
    v->w = even ? (w + 1) & ~1 : w;
    v->h = even ? (h + 1) & ~1 : h;
    fps_ratio(fps, &v->fps_num, &v->fps_den);
    v->scratch = malloc((size_t)v->w * v->h * 3);
    bool ok = v->scratch != NULL;
    int acodec = video_audio_codec_used(o);
    if (ok && audio && audio->data && audio->frames > 0 && acodec != ACODEC_NONE && (audio->channels == 1 || audio->channels == 2)) {
        // the track, as 16-bit samples (what every backend hands its encoder)
        size_t n = (size_t)audio->frames * audio->channels;
        v->audio = malloc(n * sizeof(int16_t));
        ok = v->audio != NULL;
        for (size_t i = 0; ok && i < n; i++) {
            float x = audio->data[i];
            x = x > 1.0f ? 1.0f : x < -1.0f ? -1.0f : x;
            v->audio[i] = (int16_t)lrintf(x * 32767.0f);
        }
        v->has_audio = ok;
        v->audio_frames = audio->frames;
        v->audio_rate = audio->rate;
        v->audio_ch = audio->channels;
        v->audio_codec = acodec;
        if (!ok) set_err(err, cap, N_("Memória insuficiente para o som do vídeo"));
    }
    if (ok && be == VBACK_AVI) {
        v->f = tl_fopen(path, "wb");
        ok = v->f && avi_begin(v);
        if (!ok) set_err(err, cap, N_("Não foi possível criar o arquivo"));
    }
#ifdef _WIN32
    else if (ok && be == VBACK_FFMPEG) ok = ffmpeg_begin(v, path, err, cap);
    else if (ok && be == VBACK_MF) ok = mf_begin(v, path, err, cap);
#endif
    if (!ok) {
        char dummy[8];
        video_close(v, dummy, sizeof dummy);
        tl_remove_file(path);
        return NULL;
    }
    return v;
}

bool video_write_frame(VideoWriter* v, const uint8_t* rgba, char* err, size_t cap) {
    bool ok = false;
    if (v->backend == VBACK_AVI) ok = avi_frame(v, rgba, err, cap);
#ifdef _WIN32
    else if (v->backend == VBACK_FFMPEG) ok = ffmpeg_frame(v, rgba, err, cap);
    else if (v->backend == VBACK_MF) ok = mf_frame(v, rgba, err, cap);
#endif
    if (ok) v->frames++;
    if (ok && v->has_audio) { // the sound up to the end of this frame, after it (interleaved)
        int64_t upto = (int64_t)v->frames * v->audio_rate * v->fps_den / v->fps_num;
        if (v->backend == VBACK_AVI) ok = avi_audio(v, upto);
#ifdef _WIN32
        else if (v->backend == VBACK_MF) ok = mf_audio(v, upto);
#endif
        if (!ok) set_err(err, cap, N_("Erro ao gravar o som do vídeo"));
    }
    return ok;
}

bool video_close(VideoWriter* v, char* err, size_t cap) {
    if (!v) return false;
    bool ok = true;
    // the rest of the sound, up to the end of the last frame
    int64_t upto = v->has_audio ? (int64_t)v->frames * v->audio_rate * v->fps_den / v->fps_num : 0;
    if (v->backend == VBACK_AVI && v->f) ok = avi_audio(v, upto) && avi_end(v);
#ifdef _WIN32
    if (v->backend == VBACK_FFMPEG && v->proc) ok = ffmpeg_end(v, err, cap);
    if (v->backend == VBACK_MF && v->mf && v->has_audio) ok = mf_audio(v, upto);
    if (v->backend == VBACK_MF) ok = mf_end(v) && ok;
    if (v->wav_path[0]) DeleteFileW(v->wav_path);
#endif
    if (!ok && err && cap && !err[0]) set_err(err, cap, N_("Erro ao finalizar o vídeo"));
    free(v->idx);
    free(v->audio);
    free(v->scratch);
    free(v);
    return ok;
}

int video_frames_written(const VideoWriter* v) { return v ? v->frames : 0; }
int64_t video_audio_written(const VideoWriter* v) { return v ? v->audio_written : 0; }

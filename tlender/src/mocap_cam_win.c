// Mocap by video, MC1: the PC's webcams through Windows' Media Foundation (mocap_cam.h). The device source of each
// camera (MFEnumDeviceSources), its native modes, and a Source Reader that hands RGB32 frames (its video processor
// decodes Motion JPEG and converts YUV) on a thread of the camera's own, with the sample's timestamp put on the
// tl_time_seconds() clock.
#ifdef _WIN32
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include "mocap_cam.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

static void fourcc_name(const GUID* g, char* out, size_t cap) {
    char c[5] = { (char)(g->Data1 & 0xff), (char)(g->Data1 >> 8 & 0xff), (char)(g->Data1 >> 16 & 0xff),
                  (char)(g->Data1 >> 24 & 0xff), 0 };
    if (IsEqualGUID(g, &MFVideoFormat_RGB32)) snprintf(c, sizeof c, "RGB3");
    else if (IsEqualGUID(g, &MFVideoFormat_RGB24)) snprintf(c, sizeof c, "RGB2");
    for (int i = 0; i < 4; i++)
        if (c[i] < 32 || c[i] > 126) c[i] = '?';
    snprintf(out, cap, "%s", c);
}

static void to_utf8(const wchar_t* w, char* out, size_t cap) {
    if (!cap) return;
    out[0] = 0;
    if (w) WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
    out[cap - 1] = 0;
}

static bool mf_up(bool* com) {
    HRESULT hr = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    *com = SUCCEEDED(hr);
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) {
        if (*com) CoUninitialize();
        *com = false;
        return false;
    }
    return true;
}
static void mf_down(bool com) {
    MFShutdown();
    if (com) CoUninitialize();
}

bool mocap_cam_available(void) { return true; }

static int cmp_mode(const void* a, const void* b) {
    const MocapCamMode *x = a, *y = b;
    long long px = (long long)x->width * x->height, py = (long long)y->width * y->height;
    if (px != py) return px > py ? -1 : 1;
    if (x->fps != y->fps) return x->fps > y->fps ? -1 : 1;
    return strcmp(x->format, y->format);
}

static void read_modes(IMFSourceReader* rd, MocapCamDevice* d) {
    d->mode_count = 0;
    // A camera lists each rate of a size as a mode of its own (the C920: 7 rates x 19 sizes x 3 formats); only the
    // fastest rate of each size and format is kept (the slower ones come by the exposure anyway)
    for (DWORD i = 0; i < 4096; i++) {
        IMFMediaType* t = NULL;
        if (FAILED(IMFSourceReader_GetNativeMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t))) break;
        UINT64 sz = 0, fr = 0;
        GUID sub = { 0 };
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &sz);
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_RATE, &fr);
        IMFMediaType_GetGUID(t, &MF_MT_SUBTYPE, &sub);
        IMFMediaType_Release(t);
        MocapCamMode m = { 0 };
        m.width = (int)(sz >> 32);
        m.height = (int)(sz & 0xffffffffu);
        uint32_t fn = (uint32_t)(fr >> 32), fd = (uint32_t)(fr & 0xffffffffu);
        m.fps = fn && fd ? (double)fn / fd : 0.0;
        fourcc_name(&sub, m.format, sizeof m.format);
        if (m.width <= 0 || m.height <= 0) continue;
        int same = -1;
        for (int k = 0; k < d->mode_count && same < 0; k++)
            if (d->modes[k].width == m.width && d->modes[k].height == m.height && strcmp(d->modes[k].format, m.format) == 0) same = k;
        if (same >= 0) {
            if (m.fps > d->modes[same].fps) d->modes[same].fps = m.fps;
        } else if (d->mode_count < MOCAP_CAM_MAX_MODES) {
            d->modes[d->mode_count++] = m;
        }
    }
    qsort(d->modes, (size_t)d->mode_count, sizeof d->modes[0], cmp_mode);
}

static IMFMediaSource* source_of(const char* id) {
    wchar_t wid[600];
    if (!MultiByteToWideChar(CP_UTF8, 0, id, -1, wid, (int)(sizeof wid / sizeof *wid))) return NULL;
    IMFAttributes* a = NULL;
    if (FAILED(MFCreateAttributes(&a, 2))) return NULL;
    IMFAttributes_SetGUID(a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
    IMFAttributes_SetString(a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, wid);
    IMFMediaSource* src = NULL;
    HRESULT hr = MFCreateDeviceSource(a, &src);
    IMFAttributes_Release(a);
    return SUCCEEDED(hr) ? src : NULL;
}

int mocap_cam_list_platform(MocapCamDevice* out, int cap) {
    bool com;
    if (!mf_up(&com)) return 0;
    IMFAttributes* a = NULL;
    int n = 0;
    if (SUCCEEDED(MFCreateAttributes(&a, 1))) {
        IMFAttributes_SetGUID(a, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID);
        IMFActivate** devs = NULL;
        UINT32 count = 0;
        if (SUCCEEDED(MFEnumDeviceSources(a, &devs, &count))) {
            for (UINT32 i = 0; i < count; i++) {
                if (n < cap) {
                    MocapCamDevice* d = &out[n];
                    memset(d, 0, sizeof *d);
                    WCHAR* s = NULL;
                    UINT32 len = 0;
                    if (SUCCEEDED(IMFActivate_GetAllocatedString(devs[i], &MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &s, &len))) {
                        to_utf8(s, d->name, sizeof d->name);
                        CoTaskMemFree(s);
                    }
                    s = NULL;
                    if (SUCCEEDED(IMFActivate_GetAllocatedString(devs[i], &MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_SYMBOLIC_LINK, &s, &len))) {
                        to_utf8(s, d->id, sizeof d->id);
                        CoTaskMemFree(s);
                    }
                    IMFMediaSource* src = NULL;
                    if (d->id[0] && SUCCEEDED(IMFActivate_ActivateObject(devs[i], &IID_IMFMediaSource, (void**)&src)) && src) {
                        IMFSourceReader* rd = NULL;
                        if (SUCCEEDED(MFCreateSourceReaderFromMediaSource(src, NULL, &rd)) && rd) {
                            read_modes(rd, d);
                            IMFSourceReader_Release(rd);
                        }
                        IMFMediaSource_Shutdown(src);
                        IMFMediaSource_Release(src);
                        IMFActivate_ShutdownObject(devs[i]);
                    }
                    if (d->id[0]) n++;
                }
                IMFActivate_Release(devs[i]);
            }
            CoTaskMemFree(devs);
        }
        IMFAttributes_Release(a);
    }
    mf_down(com);
    return n;
}

// --- An open webcam ------------------------------------------------------------------------------------------------

typedef struct Webcam {
    MocapCam* cam;
    char id[512];
    int want_w, want_h;
    double want_fps;
    TlThread* thread;
    volatile int quit;
    volatile int state; // 0 opening, 1 running, -1 failed
    char err[256];
    int w, h;
    double fps;
    char name[128];
} Webcam;

// The camera's native mode closest to what was asked
static IMFMediaType* pick_native(IMFSourceReader* rd, int w, int h, double fps) {
    MocapCamDevice d;
    memset(&d, 0, sizeof d);
    read_modes(rd, &d);
    int k = mocap_cam_pick_mode(&d, w, h, fps);
    if (k < 0) return NULL;
    const MocapCamMode* m = &d.modes[k];
    for (DWORD i = 0;; i++) {
        IMFMediaType* t = NULL;
        if (FAILED(IMFSourceReader_GetNativeMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, i, &t))) break;
        UINT64 sz = 0, fr = 0;
        GUID sub = { 0 };
        char fmt[8];
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_SIZE, &sz);
        IMFMediaType_GetUINT64(t, &MF_MT_FRAME_RATE, &fr);
        IMFMediaType_GetGUID(t, &MF_MT_SUBTYPE, &sub);
        fourcc_name(&sub, fmt, sizeof fmt);
        uint32_t fn = (uint32_t)(fr >> 32), fd = (uint32_t)(fr & 0xffffffffu);
        double f = fn && fd ? (double)fn / fd : 0.0;
        if ((int)(sz >> 32) == m->width && (int)(sz & 0xffffffffu) == m->height && fabs(f - m->fps) < 0.01 && strcmp(fmt, m->format) == 0)
            return t;
        IMFMediaType_Release(t);
    }
    return NULL;
}

static int webcam_main(void* arg) {
    Webcam* wc = arg;
    bool com;
    if (!mf_up(&com)) {
        snprintf(wc->err, sizeof wc->err, "%s", TR("O Media Foundation não está disponível."));
        wc->state = -1;
        return 0;
    }
    IMFMediaSource* src = source_of(wc->id);
    IMFSourceReader* rd = NULL;
    uint8_t* rgba = NULL;
    if (!src) {
        snprintf(wc->err, sizeof wc->err, "%s", TR("A câmera não abriu (em uso por outro programa ou desconectada)."));
        goto out;
    }
    IMFAttributes* ra = NULL;
    MFCreateAttributes(&ra, 2);
    if (ra) {
        IMFAttributes_SetUINT32(ra, &MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING, TRUE);
        IMFAttributes_SetUINT32(ra, &MF_READWRITE_DISABLE_CONVERTERS, FALSE);
    }
    HRESULT hr = MFCreateSourceReaderFromMediaSource(src, ra, &rd);
    if (ra) IMFAttributes_Release(ra);
    if (FAILED(hr) || !rd) {
        snprintf(wc->err, sizeof wc->err, "%s", TR("A câmera não abriu (em uso por outro programa ou desconectada)."));
        goto out;
    }
    IMFMediaType* native = pick_native(rd, wc->want_w, wc->want_h, wc->want_fps);
    if (native) {
        IMFSourceReader_SetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, native);
        IMFMediaType_Release(native);
    }
    IMFMediaType* want = NULL;
    MFCreateMediaType(&want);
    if (want) {
        IMFMediaType_SetGUID(want, &MF_MT_MAJOR_TYPE, &MFMediaType_Video);
        IMFMediaType_SetGUID(want, &MF_MT_SUBTYPE, &MFVideoFormat_RGB32);
        hr = IMFSourceReader_SetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, NULL, want);
        IMFMediaType_Release(want);
    }
    if (!want || FAILED(hr)) {
        snprintf(wc->err, sizeof wc->err, "%s", TR("O Windows não converte as imagens desta câmera."));
        goto out;
    }
    IMFMediaType* cur = NULL;
    LONG stride = 0;
    if (SUCCEEDED(IMFSourceReader_GetCurrentMediaType(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, &cur))) {
        UINT64 sz = 0, fr = 0;
        IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_SIZE, &sz);
        IMFMediaType_GetUINT64(cur, &MF_MT_FRAME_RATE, &fr);
        UINT32 st = 0;
        if (SUCCEEDED(IMFMediaType_GetUINT32(cur, &MF_MT_DEFAULT_STRIDE, &st))) stride = (LONG)st;
        wc->w = (int)(sz >> 32);
        wc->h = (int)(sz & 0xffffffffu);
        uint32_t fn = (uint32_t)(fr >> 32), fd = (uint32_t)(fr & 0xffffffffu);
        wc->fps = fn && fd ? (double)fn / fd : 30.0;
        IMFMediaType_Release(cur);
    }
    if (wc->w <= 0 || wc->h <= 0) {
        snprintf(wc->err, sizeof wc->err, "%s", TR("A câmera não disse o tamanho das imagens."));
        goto out;
    }
    if (!stride) stride = wc->w * 4;
    rgba = malloc((size_t)wc->w * wc->h * 4);
    if (!rgba) goto out;
    mocap_cam_set_mode(wc->cam, wc->w, wc->h, wc->fps);
    wc->state = 1;
    // The sample times: Media Foundation's capture sources stamp on its system clock (the performance counter in
    // 100 ns), the same as tl_time_seconds; a source that starts its stamps at 0 is put on the clock by its first
    // frame's arrival.
    bool same_clock = false, decided = false;
    double rebase = 0.0;
    while (!wc->quit) {
        DWORD flags = 0, stream = 0;
        LONGLONG ts = 0;
        IMFSample* sample = NULL;
        hr = IMFSourceReader_ReadSample(rd, (DWORD)MF_SOURCE_READER_FIRST_VIDEO_STREAM, 0, &stream, &flags, &ts, &sample);
        double arrival = tl_time_seconds();
        if (FAILED(hr) || (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
            if (sample) IMFSample_Release(sample);
            snprintf(wc->err, sizeof wc->err, "%s", TR("A câmera parou de mandar imagens."));
            wc->state = -1;
            break;
        }
        if (!sample) continue;
        double mf_now = (double)MFGetSystemTime() * 1e-7, t = (double)ts * 1e-7;
        if (!decided) {
            same_clock = fabs(t - mf_now) < 2.0;
            rebase = arrival - t;
            decided = true;
        }
        double when = same_clock ? t + (arrival - mf_now) : t + rebase;
        IMFMediaBuffer* buf = NULL;
        if (SUCCEEDED(IMFSample_ConvertToContiguousBuffer(sample, &buf)) && buf) {
            IMF2DBuffer* b2 = NULL;
            BYTE* scan0 = NULL;
            LONG pitch = 0;
            bool locked2d = false, locked = false;
            if (SUCCEEDED(IMFMediaBuffer_QueryInterface(buf, &IID_IMF2DBuffer, (void**)&b2)) && b2 &&
                SUCCEEDED(IMF2DBuffer_Lock2D(b2, &scan0, &pitch))) {
                locked2d = true;
            } else {
                BYTE* p = NULL;
                DWORD max = 0, len = 0;
                if (SUCCEEDED(IMFMediaBuffer_Lock(buf, &p, &max, &len)) && len >= (DWORD)(labs(stride) * wc->h)) {
                    locked = true;
                    pitch = stride;
                    scan0 = stride < 0 ? p + (size_t)labs(stride) * (wc->h - 1) : p;
                }
            }
            if (scan0) {
                for (int y = 0; y < wc->h; y++) { // BGRA (X) to RGBA, top row first
                    const BYTE* s = scan0 + (ptrdiff_t)y * pitch;
                    uint8_t* d = rgba + (size_t)y * wc->w * 4;
                    for (int x = 0; x < wc->w; x++) {
                        d[x * 4 + 0] = s[x * 4 + 2];
                        d[x * 4 + 1] = s[x * 4 + 1];
                        d[x * 4 + 2] = s[x * 4 + 0];
                        d[x * 4 + 3] = 255;
                    }
                }
                mocap_cam_deliver(wc->cam, rgba, wc->w, wc->h, wc->w * 4, when);
            }
            if (locked2d) IMF2DBuffer_Unlock2D(b2);
            if (locked) IMFMediaBuffer_Unlock(buf);
            if (b2) IMF2DBuffer_Release(b2);
            IMFMediaBuffer_Release(buf);
        }
        IMFSample_Release(sample);
    }
out:
    if (wc->state == 0) wc->state = -1;
    free(rgba);
    if (rd) IMFSourceReader_Release(rd);
    if (src) {
        IMFMediaSource_Shutdown(src);
        IMFMediaSource_Release(src);
    }
    mf_down(com);
    return 0;
}

static void webcam_close(MocapCam* c) {
    Webcam* wc = mocap_cam_impl(c);
    if (!wc) return;
    wc->quit = 1;
    tl_thread_join(wc->thread);
    free(wc);
}

static const MocapCamOps WEBCAM_OPS = { webcam_close, NULL, NULL };

MocapCam* mocap_cam_open_platform(const char* id, int width, int height, double fps, char* err, size_t err_cap) {
    Webcam* wc = calloc(1, sizeof *wc);
    if (!wc) return NULL;
    snprintf(wc->id, sizeof wc->id, "%s", id);
    wc->want_w = width;
    wc->want_h = height;
    wc->want_fps = fps;
    // the camera's name from the list (the id is a long symbolic link)
    snprintf(wc->name, sizeof wc->name, "%s", TR("Webcam"));
    MocapCamDevice* devs = calloc(16, sizeof *devs);
    if (devs) {
        int n = mocap_cam_list_platform(devs, 16);
        for (int i = 0; i < n; i++)
            if (strcmp(devs[i].id, id) == 0) snprintf(wc->name, sizeof wc->name, "%s", devs[i].name);
        free(devs);
    }
    wc->cam = mocap_cam_new(&WEBCAM_OPS, wc, wc->name, width, height, fps, 0);
    if (!wc->cam) {
        free(wc);
        return NULL;
    }
    wc->thread = tl_thread_start(webcam_main, wc);
    double until = tl_time_seconds() + 8.0;
    while (wc->thread && wc->state == 0 && tl_time_seconds() < until) tl_sleep_seconds(0.01);
    if (!wc->thread || wc->state != 1) {
        if (err && err_cap)
            snprintf(err, err_cap, "%s", wc->err[0] ? wc->err : TR("A câmera não abriu (em uso por outro programa ou desconectada)."));
        mocap_cam_close(wc->cam); // joins the thread (webcam_close)
        return NULL;
    }
    return wc->cam;
}

#endif

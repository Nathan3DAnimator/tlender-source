// The audio output thread (audio_device.h): WASAPI shared mode, event driven, or a null device on the clock.
#include "audio_device.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "audio.h"
#include "audio_mix.h"
#include "platform.h"

#ifdef _WIN32
#define COBJMACROS
#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <propsys.h>

static const CLSID k_clsid_enum = { 0xBCDE0395, 0xE52F, 0x467C, { 0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E } };
static const IID k_iid_enum = { 0xA95664D2, 0x9614, 0x4F35, { 0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6 } };
static const IID k_iid_client = { 0x1CB9AD4C, 0xDBFA, 0x4C32, { 0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2 } };
static const IID k_iid_render = { 0xF294ACFC, 0x3146, 0x4483, { 0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2 } };
static const IID k_iid_clock = { 0xCD63314F, 0x3FBA, 0x4A1B, { 0x81, 0x2C, 0xEF, 0x96, 0x35, 0x87, 0x28, 0xE7 } };
static const GUID k_float_sub = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static const PROPERTYKEY k_friendly_name = { { 0xA45C254E, 0xDF1C, 0x4EFD, { 0x80, 0x20, 0x67, 0xD1, 0x46, 0xA8, 0x50, 0xE0 } }, 14 };
#endif

// --- Shared state (spinlock) -------------------------------------------------------------------------------------------
enum { CMD_PLAY = 1, CMD_STOP, CMD_SEEK, CMD_SCRUB, CMD_PLAN };
typedef struct Cmd {
    int type;
    int64_t a, b;
    MixPlan* plan;
} Cmd;
#define CMD_MAX 64
#define RETIRE_MAX 64
#define SEG_MAX 64

typedef struct Segment {
    int64_t w;      // frames written when it began
    int64_t p;      // scene sample at that point
    bool active;    // playing (else silence)
} Segment;

static volatile int32_t s_lock;
static Cmd s_cmd[CMD_MAX];
static int s_cmd_count;
static MixPlan* s_retired[RETIRE_MAX];
static int s_retired_count;
static Segment s_seg[SEG_MAX];
static int s_seg_count; // a ring: the newest at (s_seg_count - 1) % SEG_MAX
static AudioDeviceStatus s_status;
static volatile int32_t s_quit, s_running;
static TlThread* s_thread;
static bool s_null_only;
// the device clock, published by the thread: frames played at a time (seconds of tl_time_seconds)
static int64_t s_played;
static double s_played_time;
static volatile int32_t s_want_state; // what the main thread asked last (0 stop, 1 play, 2 scrub)

static void lock(void) {
    while (!tl_atomic_cas(&s_lock, 0, 1)) tl_cpu_relax();
}
static void unlock(void) { tl_atomic_store(&s_lock, 0); }

static void push(Cmd c) {
    lock();
    if (s_cmd_count < CMD_MAX) {
        s_cmd[s_cmd_count++] = c;
    } else if (c.type == CMD_PLAN && c.plan) { // full: the plan can't be dropped silently
        if (s_retired_count < RETIRE_MAX) s_retired[s_retired_count++] = c.plan;
        else mix_plan_free(c.plan);
    }
    unlock();
}

// --- The renderer (audio thread) ---------------------------------------------------------------------------------------
typedef struct Render {
    MixPlan* plan;
    int state;          // 0 stopped, 1 play, 2 scrub
    int64_t pos;
    int64_t scrub_end;
    int ramp_in;        // samples faded in so far after a start / seek (AUDIO_DECLICK = done)
    int ramp_out;       // > 0: fading out, samples left
    int64_t written;
    float* buf;
    int buf_cap;
} Render;

static void new_segment(Render* r) {
    // called with the lock held
    Segment* s = &s_seg[s_seg_count % SEG_MAX];
    s->w = r->written;
    s->p = r->pos;
    s->active = r->state != 0;
    s_seg_count++;
}

static void drain(Render* r) {
    lock();
    for (int i = 0; i < s_cmd_count; i++) {
        Cmd* c = &s_cmd[i];
        switch (c->type) {
        case CMD_PLAN:
            if (r->plan && s_retired_count < RETIRE_MAX) s_retired[s_retired_count++] = r->plan;
            else if (r->plan) mix_plan_free(r->plan); // never: RETIRE_MAX plans in one frame
            r->plan = c->plan;
            break;
        case CMD_PLAY:
            r->state = 1;
            r->pos = c->a;
            r->ramp_in = 0;
            r->ramp_out = 0;
            new_segment(r);
            break;
        case CMD_SEEK:
            if (r->state) {
                r->pos = c->a;
                r->ramp_in = 0;
                r->ramp_out = 0;
                new_segment(r);
            } else {
                r->pos = c->a; // stopped: only the position the status shows
            }
            break;
        case CMD_SCRUB:
            r->state = 2;
            r->pos = c->a;
            r->scrub_end = c->a + c->b;
            r->ramp_in = 0;
            r->ramp_out = 0;
            new_segment(r);
            break;
        case CMD_STOP:
            if (r->state && !r->ramp_out) r->ramp_out = AUDIO_DECLICK;
            break;
        }
    }
    s_cmd_count = 0;
    unlock();
}

// n stereo frames into out
static void render(Render* r, float* out, int n) {
    drain(r);
    int done = 0;
    float peak0 = 0.0f, peak1 = 0.0f;
    while (done < n) {
        int len = n - done;
        float* o = out + done * 2;
        if (!r->state) {
            memset(o, 0, (size_t)len * 2 * sizeof(float));
            done += len;
            break;
        }
        if (r->state == 2 && !r->ramp_out) { // scrubbing: fade out before its end
            int64_t left = r->scrub_end - r->pos;
            if (left <= AUDIO_DECLICK) r->ramp_out = (int)(left > 1 ? left : 1);
            else if (len > left - AUDIO_DECLICK) len = (int)(left - AUDIO_DECLICK); // up to where the fade begins
        }
        if (r->ramp_out && len > r->ramp_out) len = r->ramp_out;
        audio_mix(r->plan, r->pos, len, o);
        for (int i = 0; i < len; i++) {
            float g = 1.0f;
            if (r->ramp_in < AUDIO_DECLICK) g = (float)(r->ramp_in++) / AUDIO_DECLICK;
            if (r->ramp_out) {
                float go = (float)(r->ramp_out - 1 - i) / AUDIO_DECLICK;
                if (go < 0.0f) go = 0.0f;
                g *= go;
            }
            o[2 * i] *= g;
            o[2 * i + 1] *= g;
        }
        r->pos += len;
        done += len;
        if (r->ramp_out) {
            r->ramp_out -= len;
            if (r->ramp_out <= 0) {
                r->ramp_out = 0;
                r->state = 0;
                lock();
                r->written += done; // the segment starts after what this block played
                new_segment(r);
                r->written -= done;
                unlock();
            }
        }
    }
    for (int i = 0; i < n * 2; i++) { // a hard clip at full scale
        float v = out[i];
        if (v > 1.0f) v = 1.0f;
        if (v < -1.0f) v = -1.0f;
        out[i] = v;
        float a = fabsf(v);
        if (i & 1) {
            if (a > peak1) peak1 = a;
        } else if (a > peak0) {
            peak0 = a;
        }
    }
    r->written += n;
    lock();
    s_status.state = r->state;
    s_status.position = r->pos;
    s_status.written = r->written;
    s_status.peak[0] = peak0;
    s_status.peak[1] = peak1;
    unlock();
}

static float* ensure_buf(Render* r, int n) {
    if (n > r->buf_cap) {
        float* b = realloc(r->buf, (size_t)n * 2 * sizeof(float));
        if (!b) return NULL;
        r->buf = b;
        r->buf_cap = n;
    }
    return r->buf;
}

static void publish_clock(int64_t played, double t) {
    lock();
    s_played = played;
    s_played_time = t;
    unlock();
}

// The null device: renders on the clock, 10 ms at a time
static void run_null(Render* r, int rate) {
    lock();
    s_status.hardware = false;
    s_status.rate = rate;
    s_status.buffer_frames = rate / 50;
    if (!s_status.name[0]) snprintf(s_status.name, sizeof s_status.name, "%s", "Null");
    unlock();
    double t0 = tl_time_seconds();
    while (!tl_atomic_load(&s_quit)) {
        int64_t due = (int64_t)((tl_time_seconds() - t0) * rate);
        int64_t todo = due - r->written;
        while (todo > 0) {
            int n = (int)(todo > 4096 ? 4096 : todo);
            float* b = ensure_buf(r, n);
            if (!b) break;
            render(r, b, n);
            todo -= n;
        }
        publish_clock(due, tl_time_seconds());
        tl_sleep_seconds(0.004);
    }
}

#ifdef _WIN32
// The WASAPI device: false when it can't be opened (or got lost: the caller falls back to the null device)
static bool run_wasapi(Render* r) {
    IMMDeviceEnumerator* en = NULL;
    IMMDevice* dev = NULL;
    IAudioClient* client = NULL;
    IAudioRenderClient* rc = NULL;
    IAudioClock* clock = NULL;
    WAVEFORMATEX* mix = NULL;
    HANDLE ev = NULL;
    bool ok = false;
    HRESULT hr = CoCreateInstance(&k_clsid_enum, NULL, CLSCTX_ALL, &k_iid_enum, (void**)&en);
    if (FAILED(hr)) goto done;
    hr = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    if (FAILED(hr)) goto done;
    IPropertyStore* ps = NULL;
    if (SUCCEEDED(IMMDevice_OpenPropertyStore(dev, STGM_READ, &ps))) {
        PROPVARIANT pv;
        PropVariantInit(&pv);
        if (SUCCEEDED(IPropertyStore_GetValue(ps, &k_friendly_name, &pv)) && pv.vt == VT_LPWSTR) {
            char name[128];
            WideCharToMultiByte(CP_UTF8, 0, pv.pwszVal, -1, name, sizeof name, NULL, NULL);
            lock();
            snprintf(s_status.name, sizeof s_status.name, "%s", name);
            unlock();
        }
        PropVariantClear(&pv);
        IPropertyStore_Release(ps);
    }
    hr = IMMDevice_Activate(dev, &k_iid_client, CLSCTX_ALL, NULL, (void**)&client);
    if (FAILED(hr)) goto done;
    if (FAILED(IAudioClient_GetMixFormat(client, &mix))) goto done;
    int rate = (int)mix->nSamplesPerSec;
    WAVEFORMATEXTENSIBLE fmt;
    memset(&fmt, 0, sizeof fmt);
    fmt.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    fmt.Format.nChannels = 2;
    fmt.Format.nSamplesPerSec = (DWORD)rate;
    fmt.Format.wBitsPerSample = 32;
    fmt.Format.nBlockAlign = 8;
    fmt.Format.nAvgBytesPerSec = (DWORD)rate * 8;
    fmt.Format.cbSize = 22;
    fmt.Samples.wValidBitsPerSample = 32;
    fmt.dwChannelMask = 3; // front left, front right
    fmt.SubFormat = k_float_sub;
    DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | 0x80000000 /* AUTOCONVERTPCM */ | 0x08000000 /* SRC_DEFAULT_QUALITY */;
    hr = IAudioClient_Initialize(client, AUDCLNT_SHAREMODE_SHARED, flags, 200000 /* 20 ms */, 0, (WAVEFORMATEX*)&fmt, NULL);
    if (FAILED(hr)) goto done;
    UINT32 frames = 0;
    IAudioClient_GetBufferSize(client, &frames);
    if (FAILED(IAudioClient_GetService(client, &k_iid_render, (void**)&rc))) goto done;
    IAudioClient_GetService(client, &k_iid_clock, (void**)&clock);
    UINT64 freq = 0;
    if (clock) IAudioClock_GetFrequency(clock, &freq);
    ev = CreateEventW(NULL, FALSE, FALSE, NULL);
    if (!ev || FAILED(IAudioClient_SetEventHandle(client, ev))) goto done;
    audio_set_engine_rate(rate);
    lock();
    s_status.hardware = true;
    s_status.rate = rate;
    s_status.buffer_frames = (int)frames;
    s_status.error[0] = '\0';
    unlock();
    if (!ensure_buf(r, (int)frames)) goto done;
    { // prime with silence
        BYTE* data = NULL;
        if (SUCCEEDED(IAudioRenderClient_GetBuffer(rc, frames, &data))) IAudioRenderClient_ReleaseBuffer(rc, frames, AUDCLNT_BUFFERFLAGS_SILENT);
        r->written += frames;
    }
    if (FAILED(IAudioClient_Start(client))) goto done;
    ok = true;
    int64_t base_written = 0; // what the device counted from: its position starts at 0 when it starts
    while (!tl_atomic_load(&s_quit)) {
        DWORD w = WaitForSingleObject(ev, 200);
        if (w != WAIT_OBJECT_0) {
            lock();
            s_status.underruns++;
            unlock();
        }
        UINT32 pad = 0;
        hr = IAudioClient_GetCurrentPadding(client, &pad);
        if (FAILED(hr)) break; // device lost
        UINT32 avail = frames - pad;
        if (avail > 0) {
            BYTE* data = NULL;
            hr = IAudioRenderClient_GetBuffer(rc, avail, &data);
            if (FAILED(hr)) break;
            render(r, (float*)data, (int)avail);
            IAudioRenderClient_ReleaseBuffer(rc, avail, 0);
        }
        if (clock && freq) {
            UINT64 pos = 0, qpc = 0;
            if (SUCCEEDED(IAudioClock_GetPosition(clock, &pos, &qpc))) {
                // qpc is in 100 ns units of the performance counter's time; the time now in the same units
                LARGE_INTEGER now, f;
                QueryPerformanceCounter(&now);
                QueryPerformanceFrequency(&f);
                double now100 = (double)now.QuadPart * 1e7 / (double)f.QuadPart;
                double age = (now100 - (double)qpc) * 1e-7;
                if (age < 0.0 || age > 0.1) age = 0.0;
                int64_t played = base_written + (int64_t)((double)pos * rate / (double)freq);
                publish_clock(played, tl_time_seconds() - age);
            }
        } else {
            publish_clock(r->written - (int64_t)frames, tl_time_seconds());
        }
    }
    IAudioClient_Stop(client);
    ok = !tl_atomic_load(&s_quit) ? false : true;
done:
    if (!ok) {
        lock();
        snprintf(s_status.error, sizeof s_status.error, "WASAPI: 0x%08lX", (unsigned long)hr);
        unlock();
    }
    if (ev) CloseHandle(ev);
    if (clock) IAudioClock_Release(clock);
    if (rc) IAudioRenderClient_Release(rc);
    if (mix) CoTaskMemFree(mix);
    if (client) IAudioClient_Release(client);
    if (dev) IMMDevice_Release(dev);
    if (en) IMMDeviceEnumerator_Release(en);
    return ok;
}
#endif

static int thread_main(void* arg) {
    (void)arg;
    Render r;
    memset(&r, 0, sizeof r);
#ifdef _WIN32
    HRESULT co = CoInitializeEx(NULL, COINIT_MULTITHREADED);
    // a real device; when it can't open (or is lost) the null device runs, and the hardware is tried again later
    while (!tl_atomic_load(&s_quit)) {
        if (!s_null_only && run_wasapi(&r)) break; // quit
        if (tl_atomic_load(&s_quit)) break;
        // null device for a few seconds, then the hardware again
        double until = tl_time_seconds() + (s_null_only ? 1e30 : 3.0);
        int rate = audio_engine_rate();
        lock();
        s_status.hardware = false;
        s_status.rate = rate;
        unlock();
        double t0 = tl_time_seconds();
        int64_t w0 = r.written;
        while (!tl_atomic_load(&s_quit) && tl_time_seconds() < until) {
            int64_t due = w0 + (int64_t)((tl_time_seconds() - t0) * rate);
            int64_t todo = due - r.written;
            while (todo > 0) {
                int n = (int)(todo > 4096 ? 4096 : todo);
                float* b = ensure_buf(&r, n);
                if (!b) break;
                render(&r, b, n);
                todo -= n;
            }
            publish_clock(due, tl_time_seconds());
            tl_sleep_seconds(0.004);
        }
    }
    if (SUCCEEDED(co)) CoUninitialize();
#else
    run_null(&r, audio_engine_rate());
#endif
    (void)run_null;
    lock();
    if (r.plan && s_retired_count < RETIRE_MAX) s_retired[s_retired_count++] = r.plan;
    else mix_plan_free(r.plan);
    unlock();
    free(r.buf);
    tl_atomic_store(&s_running, 0);
    return 0;
}

// --- Main thread -------------------------------------------------------------------------------------------------------

bool audio_device_init(bool null_device) {
    if (tl_atomic_load(&s_running)) return true;
    memset(&s_status, 0, sizeof s_status);
    s_status.rate = audio_engine_rate();
    s_null_only = null_device;
    s_seg_count = 0;
    s_played = 0;
    s_played_time = 0.0;
    tl_atomic_store(&s_quit, 0);
    tl_atomic_store(&s_running, 1);
    s_thread = tl_thread_start(thread_main, NULL);
    if (!s_thread) {
        tl_atomic_store(&s_running, 0);
        return false;
    }
    // the rate is known once the device opened (or failed): wait a little for it
    for (int i = 0; i < 200 && !s_null_only; i++) {
        lock();
        bool known = s_status.hardware || s_status.error[0];
        unlock();
        if (known) break;
        tl_sleep_seconds(0.005);
    }
    lock();
    s_status.running = true;
    unlock();
    return true;
}

void audio_device_shutdown(void) {
    if (!s_thread) return;
    tl_atomic_store(&s_quit, 1);
    tl_thread_join(s_thread);
    s_thread = NULL;
    lock();
    for (int i = 0; i < s_cmd_count; i++)
        if (s_cmd[i].type == CMD_PLAN) mix_plan_free(s_cmd[i].plan);
    s_cmd_count = 0;
    s_status.running = false;
    unlock();
    audio_device_collect();
}

bool audio_device_running(void) { return tl_atomic_load(&s_running) != 0; }

int audio_device_rate(void) {
    lock();
    int r = s_status.rate ? s_status.rate : audio_engine_rate();
    unlock();
    return r;
}

void audio_device_set_plan(MixPlan* plan) {
    if (!audio_device_running()) {
        mix_plan_free(plan);
        return;
    }
    Cmd c = { CMD_PLAN, 0, 0, plan };
    push(c);
}

void audio_device_collect(void) {
    MixPlan* list[RETIRE_MAX];
    lock();
    int n = s_retired_count;
    memcpy(list, s_retired, (size_t)n * sizeof list[0]);
    s_retired_count = 0;
    unlock();
    for (int i = 0; i < n; i++) mix_plan_free(list[i]);
}

void audio_device_play(int64_t sample) {
    tl_atomic_store(&s_want_state, 1);
    Cmd c = { CMD_PLAY, sample, 0, NULL };
    push(c);
}

void audio_device_stop(void) {
    tl_atomic_store(&s_want_state, 0);
    Cmd c = { CMD_STOP, 0, 0, NULL };
    push(c);
}

void audio_device_seek(int64_t sample) {
    Cmd c = { CMD_SEEK, sample, 0, NULL };
    push(c);
}

void audio_device_scrub(int64_t sample, int64_t n) {
    if (tl_atomic_load(&s_want_state) == 1) return; // playback owns the sound
    tl_atomic_store(&s_want_state, 2);
    Cmd c = { CMD_SCRUB, sample, n > AUDIO_DECLICK * 2 ? n : AUDIO_DECLICK * 2, NULL };
    push(c);
}

bool audio_device_playing(void) { return tl_atomic_load(&s_want_state) == 1; }

bool audio_device_clock(double* sample) {
    lock();
    int64_t played = s_played;
    double t = s_played_time;
    int rate = s_status.rate;
    // the segment holding the frame being heard (the newest that began at or before it)
    const Segment* seg = NULL;
    int first = s_seg_count > SEG_MAX ? s_seg_count - SEG_MAX : 0;
    for (int i = s_seg_count - 1; i >= first; i--) {
        const Segment* s = &s_seg[i % SEG_MAX];
        if (s->w <= played) {
            seg = s;
            break;
        }
    }
    bool ok = seg && seg->active && tl_atomic_load(&s_want_state) == 1;
    double v = ok ? (double)(seg->p + (played - seg->w)) : 0.0;
    unlock();
    if (!ok) return false;
    double since = tl_time_seconds() - t; // time since the clock was read
    if (since > 0.0 && since < 0.1) v += since * rate;
    *sample = v;
    return true;
}

void audio_device_status(AudioDeviceStatus* out) {
    lock();
    *out = s_status;
    unlock();
}

#include "nn_runtime.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"

int64_t nn_numel(const int64_t* shape, int nd) {
    int64_t n = 1;
    for (int i = 0; i < nd; i++) n *= shape[i];
    return n;
}

float nn_half_to_float(uint16_t h) {
    uint32_t s = (uint32_t)(h & 0x8000) << 16, e = (h >> 10) & 0x1f, m = h & 0x3ff, bits;
    if (e == 0) {
        if (m == 0) bits = s;
        else { // subnormal: normalize
            e = 127 - 15 + 1;
            while (!(m & 0x400)) m <<= 1, e--;
            bits = s | (e << 23) | ((m & 0x3ff) << 13);
        }
    } else if (e == 31) bits = s | 0x7f800000 | (m << 13);
    else bits = s | ((e + 127 - 15) << 23) | (m << 13);
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

uint16_t nn_float_to_half(float f) {
    uint32_t x;
    memcpy(&x, &f, 4);
    uint32_t s = (x >> 16) & 0x8000;
    int32_t e = (int32_t)((x >> 23) & 0xff) - 127 + 15;
    uint32_t m = x & 0x7fffff;
    if (((x >> 23) & 0xff) == 0xff) return (uint16_t)(s | 0x7c00 | (m ? 0x200 : 0));
    if (e >= 31) return (uint16_t)(s | 0x7c00);
    if (e <= 0) {
        if (e < -10) return (uint16_t)s;
        m |= 0x800000;
        uint32_t sh = (uint32_t)(14 - e);
        uint32_t r = m >> sh, rem = m & ((1u << sh) - 1), half = 1u << (sh - 1);
        if (rem > half || (rem == half && (r & 1))) r++;
        return (uint16_t)(s | r);
    }
    uint32_t r = (uint32_t)(e << 10) | (m >> 13), rem = m & 0x1fff;
    if (rem > 0x1000 || (rem == 0x1000 && (r & 1))) r++;
    return (uint16_t)(s | r);
}

#if defined(_WIN32) || defined(__ANDROID__)
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#define NN_LIB "onnxruntime.dll"
#else
#include <dlfcn.h>
#include <sys/stat.h>
#define NN_LIB "libonnxruntime.so"
#endif

#include "onnxruntime_c_api.h"

// OrtDmlApi's first member (dml_provider_factory.h would pull d3d12.h and DirectML.h)
typedef struct DmlApiHead {
    OrtStatus*(ORT_API_CALL* AppendDml)(OrtSessionOptions* options, int device_id);
} DmlApiHead;

static struct {
    volatile int32_t lock;
    bool tried, ok;
    void* lib;
    const OrtApi* api;
    OrtEnv* env;
    OrtMemoryInfo* cpu;
    OrtAllocator* alloc;
    char dir[1024];
    char version[32];
    char err[512];
} g_nn;

struct NnSession {
    OrtSession* sess;
    NnDevice device;
    char label[96];
    int nin, nout;
    char** in_names;
    char** out_names;
};

static void nn_lock(void) {
    while (!tl_atomic_cas(&g_nn.lock, 0, 1)) tl_yield();
}
static void nn_unlock(void) { tl_atomic_store(&g_nn.lock, 0); }

static bool lib_exists(const char* dir) {
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", dir, NN_LIB);
    int64_t size = 0, mtime = 0;
    return tl_file_info(p, &size, &mtime) && size > 0;
}

#ifdef _WIN32
static void exe_dir(char* out, size_t cap) {
    wchar_t w[1024];
    DWORD n = GetModuleFileNameW(NULL, w, 1024);
    if (n == 0 || n >= 1024) {
        snprintf(out, cap, ".");
        return;
    }
    while (n > 0 && w[n - 1] != L'\\' && w[n - 1] != L'/') n--;
    if (n > 0) n--; // without the separator
    w[n] = 0;
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out, (int)cap, NULL, NULL);
}
#endif

// The places looked at, in order; returns how many.
static int candidates(char (*c)[1024]) {
    int n = 0;
    const char* env = getenv("TLENDER_NN_DIR");
    if (env && env[0]) snprintf(c[n++], 1024, "%s", env);
#ifdef _WIN32
    char ed[1024];
    exe_dir(ed, sizeof ed);
    snprintf(c[n++], 1024, "%s\\nn", ed);
    const char* sam = getenv("TLENDER_SAM2_DIR");
    if (sam && sam[0]) snprintf(c[n++], 1024, "%s", sam);
    snprintf(c[n++], 1024, "%s\\sam2", ed);
#else
    char cfg[900];
    if (tl_config_dir(cfg, sizeof cfg)) snprintf(c[n++], 1024, "%s/nn", cfg);
#endif
    return n;
}

void nn_runtime_dir(char* out, size_t cap) {
    if (g_nn.ok) {
        snprintf(out, cap, "%s", g_nn.dir);
        return;
    }
    char c[4][1024];
    int n = candidates(c);
    for (int i = 0; i < n; i++)
        if (lib_exists(c[i])) {
            snprintf(out, cap, "%s", c[i]);
            return;
        }
    snprintf(out, cap, "%s", n ? c[0] : "."); // where it goes (TLENDER_NN_DIR, `nn` next to the exe, <settings>/nn)
}

bool nn_runtime_available(char* why, size_t cap) {
    if (g_nn.ok) {
        if (why && cap) why[0] = 0;
        return true;
    }
    char c[4][1024];
    int n = candidates(c);
    for (int i = 0; i < n; i++)
        if (lib_exists(c[i])) {
            if (why && cap) why[0] = 0;
            return true;
        }
    char dir[1024];
    nn_runtime_dir(dir, sizeof dir);
    if (why) snprintf(why, cap, TR("O ONNX Runtime não está instalado: falta %s em %s."), NN_LIB, dir);
    return false;
}

// A call whose failure changes nothing here: its status (when any) released
static void ort_try(OrtStatus* st) {
    if (st) g_nn.api->ReleaseStatus(st);
}

static bool ort_ok(OrtStatus* st, char* err, size_t cap, const char* what) {
    if (!st) return true;
    if (err) snprintf(err, cap, "%s: %s", what, g_nn.api->GetErrorMessage(st));
    g_nn.api->ReleaseStatus(st);
    return false;
}

static bool load_locked(const char* want_dir, char* err, size_t cap) {
    if (g_nn.ok) return true;
    char c[4][1024];
    int n = 0;
    if (want_dir && want_dir[0]) snprintf(c[n++], 1024, "%s", want_dir);
    else n = candidates(c);
    int found = -1;
    for (int i = 0; i < n && found < 0; i++)
        if (lib_exists(c[i])) found = i;
    if (found < 0) {
        snprintf(err, cap, TR("O ONNX Runtime não está instalado: falta %s em %s."), NN_LIB, n ? c[0] : ".");
        return false;
    }
    char p[1200];
    snprintf(p, sizeof p, "%s/%s", c[found], NN_LIB);
#ifdef _WIN32
    wchar_t w[1200];
    for (char* q = p; *q; q++)
        if (*q == '/') *q = '\\';
    MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
    // its dependencies (DirectML.dll) from its own folder first
    HMODULE lib = LoadLibraryExW(w, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!lib) {
        snprintf(err, cap, TR("Não foi possível carregar %s (erro %lu)."), p, (unsigned long)GetLastError());
        return false;
    }
    typedef const OrtApiBase*(ORT_API_CALL * GetBaseFn)(void);
    GetBaseFn get_base = (GetBaseFn)(void*)GetProcAddress(lib, "OrtGetApiBase");
#else
    chmod(p, 0444); // Android 14: a library loaded from the app's own files must be read-only
    void* lib = dlopen(p, RTLD_NOW | RTLD_LOCAL);
    if (!lib) {
        snprintf(err, cap, TR("Não foi possível carregar %s (%s)."), p, dlerror());
        return false;
    }
    typedef const OrtApiBase* (*GetBaseFn)(void);
    GetBaseFn get_base = (GetBaseFn)dlsym(lib, "OrtGetApiBase");
#endif
    const OrtApiBase* base = get_base ? get_base() : NULL;
    const OrtApi* api = base ? base->GetApi(ORT_API_VERSION) : NULL;
    if (!api) { // the library stays loaded (ORT does not unload cleanly)
        snprintf(err, cap, TR("Esta versão do ONNX Runtime não serve (precisa da API %d)."), ORT_API_VERSION);
        return false;
    }
    g_nn.lib = (void*)lib, g_nn.api = api;
    snprintf(g_nn.version, sizeof g_nn.version, "%s", base->GetVersionString());
    if (!ort_ok(api->CreateEnv(ORT_LOGGING_LEVEL_ERROR, "tlender", &g_nn.env), err, cap, "ONNX Runtime") ||
        !ort_ok(api->CreateCpuMemoryInfo(OrtArenaAllocator, OrtMemTypeDefault, &g_nn.cpu), err, cap, "ONNX Runtime") ||
        !ort_ok(api->GetAllocatorWithDefaultOptions(&g_nn.alloc), err, cap, "ONNX Runtime")) {
        g_nn.api = NULL;
        return false;
    }
    snprintf(g_nn.dir, sizeof g_nn.dir, "%s", c[found]);
    g_nn.ok = true;
    return true;
}

bool nn_runtime_load(const char* dir, char* err, size_t cap) {
    char tmp[256];
    if (!err) err = tmp, cap = sizeof tmp;
    nn_lock();
    bool ok = load_locked(dir, err, cap);
    nn_unlock();
    return ok;
}

const char* nn_runtime_version(void) { return g_nn.ok ? g_nn.version : ""; }

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* q = p; *q; q++)
        if (*q == '/' || *q == '\\') b = q + 1;
    return b;
}

// Session options for a device; false when that device does not start here (o released).
static bool make_options(NnDevice dev, int threads, const char* dim, int64_t dim_value, OrtSessionOptions** out) {
    const OrtApi* api = g_nn.api;
    OrtSessionOptions* o = NULL;
    OrtStatus* st = api->CreateSessionOptions(&o);
    if (st) {
        api->ReleaseStatus(st);
        return false;
    }
    ort_try(api->SetSessionGraphOptimizationLevel(o, ORT_ENABLE_ALL));
    if (threads > 0) ort_try(api->SetIntraOpNumThreads(o, threads));
    if (dim && dim[0] && !strchr(dim, '=')) { // a fixed size for a free dimension (DirectML builds a much faster graph for fixed shapes)
        st = api->AddFreeDimensionOverrideByName(o, dim, dim_value);
        if (st) api->ReleaseStatus(st);
    } else if (dim && dim[0]) { // several: "name=value,name=value" (the key's matting: height and width)
        const char* q = dim;
        while (*q) {
            char name[64];
            long long v = 0;
            int used = 0;
            if (sscanf(q, "%63[^=,]=%lld%n", name, &v, &used) != 2) break;
            st = api->AddFreeDimensionOverrideByName(o, name, (int64_t)v);
            if (st) api->ReleaseStatus(st);
            q += used;
            if (*q == ',') q++;
        }
    }
    bool ok = true;
    if (dev == NN_DEVICE_GPU) {
#ifdef _WIN32
        const void* dapi = NULL;
        st = api->GetExecutionProviderApi("DML", ORT_API_VERSION, &dapi);
        ok = st == NULL && dapi;
        if (st) api->ReleaseStatus(st);
        if (ok) {
            ort_try(api->DisableMemPattern(o)); // DirectML wants these
            ort_try(api->SetSessionExecutionMode(o, ORT_SEQUENTIAL));
            st = ((const DmlApiHead*)dapi)->AppendDml(o, 0);
            ok = st == NULL;
            if (st) api->ReleaseStatus(st);
        }
#else
        typedef OrtStatus* (*NnapiFn)(OrtSessionOptions*, uint32_t);
        NnapiFn f = (NnapiFn)dlsym(g_nn.lib, "OrtSessionOptionsAppendExecutionProvider_Nnapi");
        ok = f != NULL;
        if (ok) {
            st = f(o, 0);
            ok = st == NULL;
            if (st) api->ReleaseStatus(st);
        }
#endif
    } else if (dev == NN_DEVICE_XNNPACK) {
        char nt[16];
        snprintf(nt, sizeof nt, "%d", threads > 0 ? threads : tl_cpu_count());
        const char* keys[1] = { "intra_op_num_threads" };
        const char* vals[1] = { nt };
        st = api->SessionOptionsAppendExecutionProvider(o, "XNNPACK", keys, vals, 1);
        ok = st == NULL;
        if (st) api->ReleaseStatus(st);
        if (ok) { // XNNPACK runs its own threads: ORT's pool would only spin against them
            ort_try(api->SetIntraOpNumThreads(o, 1));
            ort_try(api->AddSessionConfigEntry(o, "session.intra_op.allow_spinning", "0"));
        }
    }
    if (!ok) {
        api->ReleaseSessionOptions(o);
        return false;
    }
    *out = o;
    return true;
}

static void session_free(NnSession* s) {
    if (!s) return;
    const OrtApi* api = g_nn.api;
    for (int i = 0; s->in_names && i < s->nin; i++)
        if (s->in_names[i]) ort_try(api->AllocatorFree(g_nn.alloc, s->in_names[i]));
    for (int i = 0; s->out_names && i < s->nout; i++)
        if (s->out_names[i]) ort_try(api->AllocatorFree(g_nn.alloc, s->out_names[i]));
    free(s->in_names), free(s->out_names);
    if (s->sess) api->ReleaseSession(s->sess);
    free(s);
}

static NnSession* open_any(const char* path, const void* bytes, size_t n, const char* label, NnDevice device,
                           int threads, const char* dim, int64_t dim_value, char* err, size_t cap) {
    char tmp[256];
    if (!err) err = tmp, cap = sizeof tmp;
    if (!nn_runtime_load(NULL, err, cap)) return NULL;
    const OrtApi* api = g_nn.api;
    const char* cpu_env = getenv("TLENDER_NN_CPU");
    if (cpu_env && cpu_env[0] == '1') device = NN_DEVICE_CPU;
    NnDevice order[3];
    int no = 0;
    if (device == NN_DEVICE_AUTO) order[no++] = NN_DEVICE_GPU, order[no++] = NN_DEVICE_CPU;
    else order[no++] = device;
    NnSession* s = calloc(1, sizeof *s);
    if (!s) return NULL;
    snprintf(s->label, sizeof s->label, "%s", label ? label : (path ? base_name(path) : "model"));
    bool ok = false;
    for (int k = 0; k < no && !ok; k++) {
        OrtSessionOptions* o = NULL;
        if (!make_options(order[k], threads, dim, dim_value, &o)) {
            snprintf(err, cap, "%s: %s", s->label, TR("o dispositivo não está disponível"));
            continue;
        }
        OrtStatus* st;
        if (path) {
#ifdef _WIN32
            wchar_t w[1200];
            char p[1200];
            snprintf(p, sizeof p, "%s", path);
            for (char* q = p; *q; q++)
                if (*q == '/') *q = '\\';
            MultiByteToWideChar(CP_UTF8, 0, p, -1, w, 1200);
            st = api->CreateSession(g_nn.env, w, o, &s->sess);
#else
            st = api->CreateSession(g_nn.env, path, o, &s->sess);
#endif
        } else {
            st = api->CreateSessionFromArray(g_nn.env, bytes, n, o, &s->sess);
        }
        ok = ort_ok(st, err, cap, s->label);
        api->ReleaseSessionOptions(o);
        if (ok) s->device = order[k];
        else s->sess = NULL;
    }
    if (!ok) {
        session_free(s);
        return NULL;
    }
    size_t ni = 0, nout = 0;
    ort_try(api->SessionGetInputCount(s->sess, &ni));
    ort_try(api->SessionGetOutputCount(s->sess, &nout));
    s->nin = (int)ni, s->nout = (int)nout;
    s->in_names = calloc(ni ? ni : 1, sizeof(char*));
    s->out_names = calloc(nout ? nout : 1, sizeof(char*));
    for (size_t i = 0; i < ni; i++) {
        OrtStatus* st = api->SessionGetInputName(s->sess, i, g_nn.alloc, &s->in_names[i]);
        if (st) api->ReleaseStatus(st);
    }
    for (size_t i = 0; i < nout; i++) {
        OrtStatus* st = api->SessionGetOutputName(s->sess, i, g_nn.alloc, &s->out_names[i]);
        if (st) api->ReleaseStatus(st);
    }
    if (err && cap) err[0] = 0;
    return s;
}

NnSession* nn_open_file(const char* path, NnDevice device, int threads, char* err, size_t cap) {
    return open_any(path, NULL, 0, NULL, device, threads, NULL, 0, err, cap);
}

NnSession* nn_open_fixed(const char* path, NnDevice device, int threads, const char* dim, int64_t value, char* err,
                         size_t cap) {
    return open_any(path, NULL, 0, NULL, device, threads, dim, value, err, cap);
}

NnSession* nn_open_memory(const void* bytes, size_t n, const char* label, NnDevice device, int threads, char* err,
                          size_t cap) {
    return open_any(NULL, bytes, n, label, device, threads, NULL, 0, err, cap);
}

void nn_close(NnSession* s) { session_free(s); }

NnDevice nn_device(const NnSession* s) { return s ? s->device : NN_DEVICE_CPU; }

const char* nn_device_name(const NnSession* s) {
    if (!s) return "";
    switch (s->device) {
#ifdef _WIN32
    case NN_DEVICE_GPU: return "DirectML (GPU)";
#else
    case NN_DEVICE_GPU: return "NNAPI";
#endif
    case NN_DEVICE_XNNPACK: return "XNNPACK";
    default: return "CPU";
    }
}

int nn_input_count(const NnSession* s) { return s ? s->nin : 0; }
int nn_output_count(const NnSession* s) { return s ? s->nout : 0; }
const char* nn_input_name(const NnSession* s, int i) { return s && i >= 0 && i < s->nin && s->in_names[i] ? s->in_names[i] : ""; }
const char* nn_output_name(const NnSession* s, int i) { return s && i >= 0 && i < s->nout && s->out_names[i] ? s->out_names[i] : ""; }

int nn_input_shape(const NnSession* s, int i, int64_t shape[NN_MAX_DIMS]) {
    if (!s || i < 0 || i >= s->nin) return 0;
    const OrtApi* api = g_nn.api;
    OrtTypeInfo* ti = NULL;
    const OrtTensorTypeAndShapeInfo* tt = NULL;
    size_t nd = 0;
    OrtStatus* st = api->SessionGetInputTypeInfo(s->sess, (size_t)i, &ti);
    if (st) {
        api->ReleaseStatus(st);
        return 0;
    }
    st = api->CastTypeInfoToTensorInfo(ti, &tt);
    if (!st && tt) st = api->GetDimensionsCount(tt, &nd);
    if (!st && tt && nd <= NN_MAX_DIMS) st = api->GetDimensions(tt, shape, nd);
    if (st) api->ReleaseStatus(st), nd = 0;
    api->ReleaseTypeInfo(ti);
    return (int)nd;
}

static size_t type_size(int t) {
    switch (t) {
    case NN_U8: return 1;
    case NN_F16: return 2;
    case NN_I64: return 8;
    default: return 4;
    }
}

bool nn_run(NnSession* s, const NnTensor* in, int nin, NnOutput* out, int nout, char* err, size_t cap) {
    char tmp[256];
    if (!err) err = tmp, cap = sizeof tmp;
    if (!s || !g_nn.api || nin > 16 || nout > 16) return false;
    const OrtApi* api = g_nn.api;
    OrtValue* iv[16] = { 0 };
    OrtValue* ov[16] = { 0 };
    const char* inames[16];
    const char* onames[16];
    bool ok = true;
    for (int i = 0; i < nin && ok; i++) {
        int t = in[i].type ? (int)in[i].type : NN_F32;
        inames[i] = in[i].name;
        size_t bytes = (size_t)nn_numel(in[i].shape, in[i].nd) * type_size(t);
        ok = ort_ok(api->CreateTensorWithDataAsOrtValue(g_nn.cpu, (void*)in[i].data, bytes, in[i].shape, (size_t)in[i].nd,
                                                        (ONNXTensorElementDataType)t, &iv[i]),
                    err, cap, s->label);
    }
    for (int i = 0; i < nout; i++) onames[i] = out[i].name;
    if (ok) ok = ort_ok(api->Run(s->sess, NULL, inames, (const OrtValue* const*)iv, (size_t)nin, onames, (size_t)nout, ov), err, cap, s->label);
    for (int i = 0; ok && i < nout; i++) {
        NnOutput* o = &out[i];
        if (!o->data && !o->alloc) continue;
        void* d = NULL;
        OrtTensorTypeAndShapeInfo* ti = NULL;
        size_t cnt = 0, nd = 0;
        ONNXTensorElementDataType et = ONNX_TENSOR_ELEMENT_DATA_TYPE_FLOAT;
        ok = ort_ok(api->GetTensorMutableData(ov[i], &d), err, cap, s->label) &&
             ort_ok(api->GetTensorTypeAndShape(ov[i], &ti), err, cap, s->label) &&
             ort_ok(api->GetTensorShapeElementCount(ti, &cnt), err, cap, s->label) &&
             ort_ok(api->GetTensorElementType(ti, &et), err, cap, s->label) &&
             ort_ok(api->GetDimensionsCount(ti, &nd), err, cap, s->label);
        if (ok && nd <= NN_MAX_DIMS) ok = ort_ok(api->GetDimensions(ti, o->shape, nd), err, cap, s->label);
        if (ti) api->ReleaseTensorTypeAndShapeInfo(ti);
        o->nd = (int)nd;
        if (!ok) break;
        size_t es = type_size((int)et);
        if (o->alloc) {
            o->data = malloc(cnt * es + 1);
            if (!o->data) {
                ok = false;
                break;
            }
        } else if (cnt != o->count) {
            snprintf(err, cap, "%s: %s (%zu != %zu)", s->label, TR("saída com tamanho inesperado"), cnt, o->count);
            ok = false;
            break;
        }
        o->count = cnt;
        if (cnt) memcpy(o->data, d, cnt * es);
    }
    for (int i = 0; i < 16; i++) {
        if (iv[i]) api->ReleaseValue(iv[i]);
        if (ov[i]) api->ReleaseValue(ov[i]);
    }
    return ok;
}

#else // no runtime on this platform

struct NnSession { int unused; };
void nn_runtime_dir(char* out, size_t cap) { snprintf(out, cap, "nn"); }
bool nn_runtime_available(char* why, size_t cap) {
    if (why) snprintf(why, cap, "%s", TR("O ONNX Runtime não está disponível neste sistema."));
    return false;
}
bool nn_runtime_load(const char* dir, char* err, size_t cap) {
    (void)dir;
    return nn_runtime_available(err, cap);
}
const char* nn_runtime_version(void) { return ""; }
NnSession* nn_open_file(const char* p, NnDevice d, int t, char* err, size_t cap) {
    (void)p, (void)d, (void)t;
    nn_runtime_available(err, cap);
    return NULL;
}
NnSession* nn_open_fixed(const char* p, NnDevice d, int t, const char* dim, int64_t v, char* err, size_t cap) {
    (void)p, (void)d, (void)t, (void)dim, (void)v;
    nn_runtime_available(err, cap);
    return NULL;
}
NnSession* nn_open_memory(const void* b, size_t n, const char* l, NnDevice d, int t, char* err, size_t cap) {
    (void)b, (void)n, (void)l, (void)d, (void)t;
    nn_runtime_available(err, cap);
    return NULL;
}
void nn_close(NnSession* s) { (void)s; }
const char* nn_device_name(const NnSession* s) { (void)s; return ""; }
NnDevice nn_device(const NnSession* s) { (void)s; return NN_DEVICE_CPU; }
int nn_input_count(const NnSession* s) { (void)s; return 0; }
int nn_output_count(const NnSession* s) { (void)s; return 0; }
const char* nn_input_name(const NnSession* s, int i) { (void)s, (void)i; return ""; }
const char* nn_output_name(const NnSession* s, int i) { (void)s, (void)i; return ""; }
int nn_input_shape(const NnSession* s, int i, int64_t shape[NN_MAX_DIMS]) { (void)s, (void)i, (void)shape; return 0; }
bool nn_run(NnSession* s, const NnTensor* in, int nin, NnOutput* out, int nout, char* err, size_t cap) {
    (void)s, (void)in, (void)nin, (void)out, (void)nout;
    nn_runtime_available(err, cap);
    return false;
}
#endif

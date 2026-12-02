// The neural networks' runtime, shared by the rotoscoping (SAM 2, roto_sam.c) and the video mocap (mocap_nn.c): the
// ONNX Runtime (Microsoft, MIT) loaded at run time, nothing linked. Windows: onnxruntime.dll with DirectML (any DX12
// GPU), else the CPU. Android: libonnxruntime.so (from the official onnxruntime-android package, downloaded on the
// first use by mocap_models.c) with NNAPI or XNNPACK, else the CPU. Without the runtime every call says why.
//
// Where the runtime is (the first folder with the library): TLENDER_NN_DIR, `nn` next to the executable, the SAM 2
// folder (TLENDER_SAM2_DIR or `sam2` next to the executable: the packages before 0.29 kept it there); Android:
// <settings>/nn. TLENDER_NN_CPU=1 keeps every session on the CPU.
// No UI here. The sessions can run from any thread (one run at a time per session).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// The element types (the ONNX numbers)
typedef enum NnType { NN_F32 = 1, NN_U8 = 2, NN_I32 = 6, NN_I64 = 7, NN_F16 = 10 } NnType;

// Where a session runs. AUTO: the GPU (or the phone's accelerator) when it starts, else the CPU.
typedef enum NnDevice {
    NN_DEVICE_AUTO = 0,
    NN_DEVICE_CPU,
    NN_DEVICE_GPU,     // DirectML on Windows; on Android NNAPI
    NN_DEVICE_XNNPACK, // Android / ARM: the CPU kernels tuned for phones
} NnDevice;

#define NN_MAX_DIMS 8

typedef struct NnTensor {
    const char* name;
    const void* data;
    int64_t shape[NN_MAX_DIMS];
    int nd;
    NnType type; // 0: NN_F32
} NnTensor;

// An output. data given (and alloc false): the result is copied there and must have exactly `count` elements (the
// size checked); data NULL and alloc false: skipped; alloc: malloc'd into data (free it), count set. shape/nd are
// always filled for the outputs not skipped.
typedef struct NnOutput {
    const char* name;
    void* data;
    size_t count;
    bool alloc;
    int64_t shape[NN_MAX_DIMS];
    int nd;
} NnOutput;

typedef struct NnSession NnSession;

// The folder of the runtime in use (or the first place looked at when there is none), UTF-8.
void nn_runtime_dir(char* out, size_t cap);
// True when the runtime library is there (loads nothing); else why not, translated.
bool nn_runtime_available(char* why, size_t cap);
// Loads the library once (the Android one from `dir` when given, NULL: the usual places); false with err.
bool nn_runtime_load(const char* dir, char* err, size_t cap);
// The runtime's version ("1.24.4"), "" before it loads.
const char* nn_runtime_version(void);

// A model from a file (.onnx) or from memory (the bytes may be freed after). threads 0: the runtime's default.
NnSession* nn_open_file(const char* path_utf8, NnDevice device, int threads, char* err, size_t cap);
NnSession* nn_open_memory(const void* bytes, size_t n, const char* label, NnDevice device, int threads, char* err,
                          size_t cap);
// The same with a free dimension fixed to a size (an input's "batch" or "N"): DirectML builds a graph several times
// faster for fixed shapes (RTMW-m 17.8 -> 4.7 ms on an RTX 3060); the inputs must then have that size. Several at
// once: dim = "name=value,name=value" (value ignored).
NnSession* nn_open_fixed(const char* path_utf8, NnDevice device, int threads, const char* dim, int64_t value, char* err,
                         size_t cap);
void nn_close(NnSession* s);
// What runs it: "DirectML (GPU)", "CPU", "NNAPI", "XNNPACK".
const char* nn_device_name(const NnSession* s);
NnDevice nn_device(const NnSession* s);
// The model's inputs and outputs: count, and the name of each (valid while the session lives).
int nn_input_count(const NnSession* s);
int nn_output_count(const NnSession* s);
const char* nn_input_name(const NnSession* s, int i);
const char* nn_output_name(const NnSession* s, int i);
// The declared shape of input i (-1 for a free dimension); returns nd.
int nn_input_shape(const NnSession* s, int i, int64_t shape[NN_MAX_DIMS]);

// Runs the model. False with err ("<model>: why").
bool nn_run(NnSession* s, const NnTensor* in, int nin, NnOutput* out, int nout, char* err, size_t cap);

// Element count of a tensor's shape.
int64_t nn_numel(const int64_t* shape, int nd);
// IEEE half <-> float (the converted models and FP16 inputs).
float nn_half_to_float(uint16_t h);
uint16_t nn_float_to_half(float f);

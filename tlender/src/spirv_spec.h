// Specializing SPIR-V before the driver sees it (SPIRV-Tools' optimizer, linked from the Vulkan SDK).
//
// The path tracer's modules carry every feature behind specialization constants (lamps, Render X, hair, the node
// groups...). The NVIDIA driver compiles the whole module before it folds them: a module with node programs and no node
// group on took 10 s for what is 3 s of code. Here the constants are frozen to the pipeline's values and the code they
// switch off is removed first (3.66 MB -> 0.38 MB of SPIR-V), so the driver only compiles what runs. The same code
// once folded: the image does not change.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// One specialization constant: its SpecId and 32-bit value (the pipelines' constants are all 32-bit ints).
typedef struct SpirvConst {
    uint32_t id;
    uint32_t value;
} SpirvConst;

// The module with the constants frozen and the dead code removed (malloc'ed, *out_size in bytes); NULL when the
// optimizer fails (the caller hands the driver the module and its constants as before). Thread-safe.
uint32_t* spirv_specialize(const uint32_t* code, size_t size, const SpirvConst* consts, int count, size_t* out_size);

// The folder of the specialized modules next to a pipeline cache file ("<its folder>/kernels"; "" for ""). The first
// call of a run empties it when it has grown past a few hundred files (old versions' kernels: made again on demand).
void spirv_spec_dir(const char* cache_path, char* out, size_t cap);

// The same, kept in the folder `dir` (one file per module and constants, named by their hash): the next start reads
// it back instead of running the optimizer (~1-3 s for a big module), and the driver's pipeline cache then finds the
// same module. dir NULL or "": no files.
uint32_t* spirv_specialize_cached(const char* dir, const uint32_t* code, size_t size, const SpirvConst* consts, int count,
                                  size_t* out_size);

// Measuring cold compiles (TLENDER_COLD_PIPES=1): the module with an OpSourceExtension "nonce-<n>" that is new every
// call, so the driver's own shader cache (outside Tlender) never answers. NULL when the module has no place for it.
uint32_t* spirv_with_nonce(const uint32_t* code, size_t size, size_t* out_size);
// True when TLENDER_COLD_PIPES=1.
bool spirv_cold_pipes(void);

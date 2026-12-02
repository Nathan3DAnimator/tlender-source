// The key's PBR maps (Key inteligente A5): from the cutout of the footage (keyplane.h: the plane's image, the clip
// undistorted with the matte as alpha) the maps a 3D material needs so the scene's lights light the person as an object
// of their own: Albedo (the color without the footage's light), Normal (the shape's facing), Roughness and Metallic.
// No UI here (also in the tests).
//
// Engines (each map has its own; AUTO takes the network when installed, else the own path):
// - Normal: MoGe-2 (Microsoft, Wang et al. 2025; code and weights MIT, the official ONNX of Ruicheng/moge-2-*-normal-onnx):
//   a ViT that gives the image's normals in the camera's frame. ViT-S (140 MB, also the phone's) or ViT-B (420 MB, PC).
// - Albedo, Roughness, Metallic: Marigold IID-appearance v1-1 (ETH Zurich PRS, Ke et al. / Garcia et al.; code Apache
//   2.0, weights CreativeML Open RAIL++-M): a Stable Diffusion 2 fine-tune (latent diffusion, a few DDIM steps), exported
//   to ONNX in three parts (VAE encoder, UNet, VAE decoder) by tools/marigold_export.py on the user's machine from the
//   official weights (tools/fetch_marigold.ps1); PC only (a ~1.7 GB UNet in fp16, a GPU with ~4 GB).
// - Own (no network: the phone without the model, the fallback):
//   normals by inflating the silhouette: the Poisson problem lap(u) = -4 inside the alpha (u = 0 on its border), the
//   height sqrt(u) (exact for a disk: a sphere; for a strip: a cylinder), its gradient the normal, plus optional detail
//   from the image's shading; the light fitted to the image (ambient + a directional light on those normals, the best
//   direction of a grid and the least squares of the two strengths); albedo = the image (linear) / that shading;
//   roughness and metallic the constants of the parameters.
//
// Conventions (KeyPbrMaps): row 0 at the bottom (as RotoRGB); the normals in the camera's (= the plane's tangent) frame
// x right, y up, z toward the camera (OpenGL normal maps: a flat one is 0.5, 0.5, 1); the albedo sRGB-encoded 0..1 (as
// a color texture); roughness / metallic linear 0..1. Outside the alpha (< 1/255) the maps hold neutral values (albedo
// 0, a flat normal, the parameters' roughness and metallic).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "roto_auto.h"

typedef enum KeyPbrEngine { KPBR_AUTO = 0, KPBR_NETWORK = 1, KPBR_OWN = 2, KPBR_ENGINE_COUNT } KeyPbrEngine;

typedef struct KeyPbrParams {
    int normal_engine;   // KeyPbrEngine (the network: MoGe-2)
    int material_engine; // KeyPbrEngine (the network: Marigold IID-appearance)
    bool normal_hq;      // MoGe-2 ViT-B when installed (else the ViT-S)
    int moge_tokens;     // MoGe-2's resolution (its patches; 1200..3600), 0: 2500
    int marigold_steps;  // DDIM steps (1..10), 0: 4
    int marigold_side;   // Marigold's processing size (the longer side, a multiple of 64), 0: 768
    float roughness;     // the own path's roughness (and where the network is off), 0..1
    float metallic;      // the own path's metallic, 0..1
    float detail;        // the own normals: how much the image's shading bends them (0..1)
    // Marigold's metallic map instead of the constant `metallic` (off by default: measured on the test scene its
    // metallic took glossy plastic for metal, 0.41 mean error against 0.08 of a constant 0; its albedo and roughness
    // beat the own path there, so those are always taken)
    bool metal_from_network;
} KeyPbrParams;
void key_pbr_params_default(KeyPbrParams* p);

typedef struct KeyPbrMaps {
    int w, h;
    float* albedo; // w * h * 3, sRGB-encoded 0..1
    float* normal; // w * h * 3, unit, camera frame (x right, y up, z toward the camera)
    float* rough;  // w * h
    float* metal;  // w * h
    float* alpha;  // w * h (a copy of the input's)
} KeyPbrMaps;
bool key_pbr_maps_alloc(KeyPbrMaps* m, int w, int h);
void key_pbr_maps_free(KeyPbrMaps* m);

typedef struct KeyPbrReport {
    int normal_by;       // KPBR_NETWORK or KPBR_OWN: who made the normals
    int material_by;     // who made albedo / roughness / metallic
    char normal_model[48], material_model[48]; // "MoGe-2 ViT-S", "Marigold IID-appearance v1-1", "próprio"
    char normal_device[48], material_device[48];
    double ms_normal, ms_material;
    float light_dir[3];  // the own light fit (camera frame), its ambient and directional strengths
    float light_ambient, light_strength;
    char why[256];       // why a network was not used (AUTO without the model, a failed run), "" when it was
} KeyPbrReport;

// The maps of one image (img: the clip's sRGB-like values 0..1, row 0 at the bottom; alpha w * h, 0..1). The networks
// see the whole image (their context), the maps are kept only inside the alpha. False with err (no memory, a network
// asked by name that is not there or failed).
bool key_pbr_compute(const RotoRGB* img, const float* alpha, const KeyPbrParams* p, KeyPbrMaps* out, KeyPbrReport* rep,
                     char* err, size_t err_cap);

// --- The pieces (the tests measure each one) ---
// The own normals (w * h * 3) of the alpha's shape, with `detail` of the image's shading (0: the silhouette only).
bool key_pbr_normals_own(const RotoRGB* img, const float* alpha, float detail, float* normal);
// MoGe-2's normals (w * h * 3, the convention above); tokens 0: the default. False with err.
bool key_pbr_normals_moge(const RotoRGB* img, bool hq, int tokens, float* normal, char* model, size_t model_cap,
                          char* device, size_t device_cap, char* err, size_t err_cap);
// The light of the image on those normals (inside the alpha > 0.5): shading = ambient + strength * max(0, n . dir), in
// the image's linear luminance. False when too few pixels.
bool key_pbr_light_fit(const RotoRGB* img, const float* alpha, const float* normal, float dir[3], float* ambient,
                       float* strength);
// The own albedo (w * h * 3, sRGB-encoded): the image (linear) over that shading, scaled so the most lit part keeps its
// color (the shading's 95th percentile = 1).
bool key_pbr_albedo_own(const RotoRGB* img, const float* alpha, const float* normal, const float dir[3], float ambient,
                        float strength, float* albedo);
// Marigold IID-appearance: albedo (sRGB-encoded), roughness, metallic (each w * h, may be NULL). False with err.
bool key_pbr_material_marigold(const RotoRGB* img, int steps, int side, float* albedo, float* rough, float* metal,
                               char* device, size_t device_cap, char* err, size_t err_cap);

// Which networks are there (installed and the runtime found); else why not, translated.
bool key_pbr_moge_available(bool hq, char* why, size_t cap);
bool key_pbr_marigold_available(char* why, size_t cap);
// Closes the networks' sessions (they stay open between frames).
void key_pbr_release_all(void);

// --- Measures (the tests) ---
// The mean angle (degrees) between two normal maps, weighted by w (w * h; NULL: every pixel), over n pixels.
double key_pbr_angular_error(const float* a, const float* b, const float* w, size_t n);
// The albedo error in linear color, scale invariant (the best single scale of a against the truth t, as the intrinsic
// images' si-MSE): the RMSE after that scale, weighted by w. a, t sRGB-encoded (3 per pixel).
double key_pbr_albedo_error(const float* a, const float* t, const float* w, size_t n);
// The mean absolute difference of two scalar maps weighted by w.
double key_pbr_scalar_error(const float* a, const float* t, const float* w, size_t n);

// --- Files ---
// The four maps as images: <prefix>_albedo, _normal, _roughness, _metallic (+ .png or .exr). PNG: 16 bits, the albedo
// sRGB with the alpha, the normal encoded (n + 1) / 2, the scalars gray; EXR (half): the albedo linear premultiplied with
// the alpha, the normal's raw components, the scalars. format: IMF_PNG or IMF_OPEN_EXR. False with err.
bool key_pbr_write_maps(const char* prefix, const KeyPbrMaps* m, int format, char* err, size_t err_cap);
// The map names (the files' suffixes): "albedo", "normal", "roughness", "metallic".
const char* key_pbr_map_name(int map);
enum { KPBR_MAP_ALBEDO, KPBR_MAP_NORMAL, KPBR_MAP_ROUGH, KPBR_MAP_METAL, KPBR_MAP_COUNT };

// The key (rotoscoping without a green screen): from a coarse mask of the object to a continuous alpha with hair and
// soft edges, the chain of the fine matte:
//   pins (circles that include or exclude everything inside) -> segmentation (SAM 2.1, roto_sam.h, or the own GrabCut,
//   roto_auto.h) -> an adaptive trimap (the unknown band follows the edge: narrow on a clean contour, wide where the
//   edge has detail, where the segmentation is unsure or where the colors mix) -> matting of the unknown band.
// The matting: ViTMatte (Yao et al. 2023, hustvl; Apache 2.0 weights, downloaded through the catalog of
// mocap_models.h, MOCAP_SET_KEY) through nn_runtime.h, in tiles at full resolution; without the model (or on the phone)
// the own matting: the colors of the object and of the background carried into the band (push-pull), the alpha by
// projection onto the line between them, refined by a guided filter (He et al. 2010).
// No UI here (also in the tests). One network at a time, not thread safe (one job at a time, like roto_sam.h).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "roto_auto.h"

// Trimap values
enum { ROTO_TRI_BG = 0, ROTO_TRI_UNKNOWN = 128, ROTO_TRI_FG = 255 };

// Who mattes the unknown band. Auto: ViTMatte when installed, else the own. Edge: the matting of before the key (the
// guided filter on a thin band around the segmentation: what roto_auto_soften does), no trimap.
typedef enum RotoMatting { ROTO_MATTING_AUTO, ROTO_MATTING_VITMATTE, ROTO_MATTING_OWN, ROTO_MATTING_EDGE } RotoMatting;

typedef struct RotoMatteParams {
    int matting;      // RotoMatting
    float band;       // the unknown band's half width at a clean edge, a fraction of the larger side (0.004: 8 px at 1080p)
    float detail;     // how far the band may grow where the edge has detail, in bands (20: hair strands reach far)
    int tile;         // ViTMatte's tile side (pixels, a multiple of 32; 1024)
    bool high_quality; // ViTMatte-B when installed (else S)
    // The optional screen (roto_cutout.h, RotoScreen: none, green, blue): its color drives a chroma alpha mixed into the
    // unknown band with screen_weight (0..1). screen_rgb[0] < 0: the color estimated from the background pixels.
    int screen;
    float screen_rgb[3];
    float screen_weight;
} RotoMatteParams;
void roto_matte_params_default(RotoMatteParams* p);

// The adaptive trimap of a frame. coarse: the segmentation (w * h, row 0 at the bottom, >= 128 inside; soft values
// count as unsure). prob: optional (NULL), the segmentation's probability per pixel (0..1: SAM's sigmoid), the pixels
// between 0.1 and 0.9 near the edge become unknown. pins: optional, the seed in pixels (box ignored): its circles are
// known (inside the include ones 255, the exclude ones 0). trimap: w * h, ROTO_TRI_*. False without memory.
bool roto_trimap(const RotoRGB* img, const uint8_t* coarse, const float* prob, const RotoSeedPx* pins,
                 const RotoMatteParams* p, uint8_t* trimap);

// ViTMatte's files: true when the model and the runtime are there (loads nothing), else why not (translated).
bool roto_matte_available(bool high_quality, char* why, size_t cap);
typedef struct RotoMatteNet RotoMatteNet;
// Loads the runtime and the model once (seconds the first time) and keeps it; NULL with err. TLENDER_NN_CPU=1: CPU.
RotoMatteNet* roto_matte_get(bool high_quality, char* err, size_t cap);
void roto_matte_release_all(void); // at exit
const char* roto_matte_device(const RotoMatteNet* n); // "DirectML (GPU)", "CPU"
const char* roto_matte_model(const RotoMatteNet* n);  // "ViTMatte-S"
const RotoMatteNet* roto_matte_loaded(void);           // the loaded one, NULL before the first use

// ViTMatte on the trimap's unknown band, in tiles of p->tile (with overlap, blended): alpha (w * h floats 0..1, row 0
// at the bottom) gets the network's value in the unknown pixels and 0 / 1 in the known ones. False with err.
bool roto_matte_vitmatte(RotoMatteNet* n, const RotoRGB* img, const uint8_t* trimap, const RotoMatteParams* p,
                         float* alpha, char* err, size_t cap);
// The same image / trimap pipeline on one crop exactly as the official processor (VitMatteImageProcessor: RGB / 255,
// (v - 0.5) / 0.5, the trimap / 255 as the 4th channel, padded with zeros to a multiple of 32): the network's raw
// alpha of the whole crop (w * h, row 0 at the bottom). For the reference tests.
bool roto_matte_vitmatte_raw(RotoMatteNet* n, const RotoRGB* img, const uint8_t* trimap, float* alpha, char* err,
                             size_t cap);

// The own matting of the unknown band (no model): alpha as above. prior: optional (NULL), the segmentation (w * h,
// 0..255), what the alpha falls back to where the colors cannot be trusted (deep in a wide band, F and B alike).
bool roto_matte_own(const RotoRGB* img, const uint8_t* trimap, const uint8_t* prior, float* alpha);

// What the last roto_matte_frame did (the UI and the bench): the matting used, why not ViTMatte, the device, the
// unknown band's share of the frame and the seconds of the trimap and of the matting.
typedef struct RotoMatteReport {
    int matting;        // RotoMatting actually used (never AUTO)
    char device[64];
    char note[512];
    float unknown;      // fraction of the frame in the unknown band
    double t_trimap, t_matting;
} RotoMatteReport;
const RotoMatteReport* roto_matte_last_report(void);
// The trimap of the last roto_matte_frame (w * h, row 0 at the bottom; NULL before one): the editor's overlay, the tests.
const uint8_t* roto_matte_last_trimap(int* w, int* h);

// The whole chain after the segmentation: coarse (+ prob) -> trimap -> matting -> out (w * h, 16 bits, row 0 at the
// bottom). ROTO_MATTING_EDGE: the coarse mask softened by roto_auto_soften (ap, may be NULL), widened to 16 bits.
// With ViTMatte asked for (not auto) and missing: false with err. False without memory.
bool roto_matte_frame(const RotoRGB* img, const uint8_t* coarse, const float* prob, const RotoSeedPx* pins,
                      const RotoMatteParams* p, const RotoAutoParams* ap, uint16_t* out, char* err, size_t cap);
// The same with the trimap already made (tri_in: roto_trimap with p, as for ViTMatte; NULL: made here). Used only when
// ViTMatte mattes (the own matting's trimap is a narrower one, made here). Lets the job make the next frame's trimap on
// the CPU while the network runs on this one.
bool roto_matte_frame_tri(const RotoRGB* img, const uint8_t* coarse, const float* prob, const RotoSeedPx* pins,
                          const RotoMatteParams* p, const RotoAutoParams* ap, const uint8_t* tri_in, uint16_t* out,
                          char* err, size_t cap);

// The quality of an alpha against the true one (the tests and the bench; both w * h floats 0..1), the measures of the
// matting benchmarks (Rhemann et al. 2009, Composition-1k): SAD = sum |a - t| / 1000, MSE = mean (a - t)^2, Grad =
// sum (|grad a| - |grad t|)^2 / 1000 with derivatives of a Gaussian (sigma 1.4). mask: optional, only where it is
// nonzero (the unknown band of the benchmarks).
typedef struct RotoMatteError {
    double sad, mse, grad;
    long pixels;
} RotoMatteError;
void roto_matte_error(const float* alpha, const float* truth, int w, int h, const uint8_t* mask, RotoMatteError* e);

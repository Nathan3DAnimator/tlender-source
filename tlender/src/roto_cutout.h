// The key's cutout (A2, after the fine matte of roto_matte.h): the color of the object where it is partly transparent,
// the optional help of a green / blue screen, the alpha kept steady in time and the RGBA export.
//   - Foreground color: in the soft edge the clip's pixel is a mix I = a F + (1 - a) B; using I as the color brings
//     the background into the edge (a blue halo on a blue wall). F and B are estimated per pixel by the multilevel
//     method of Germer et al. 2020 ("Fast Multi-Level Foreground Estimation", reimplemented from the paper): on a
//     pyramid from 1 x 1 up to the image, each pixel solves the 2 x 2 least squares of the compositing equation plus a
//     smoothness to its 4 neighbors weighted by the alpha's gradient, so F follows the object's own local color (never
//     the far parts a push-pull would mix in).
//   - Screen (optional): the user says the background is a green / blue screen; its color (picked or estimated from the
//     background pixels) drives a chroma alpha in the unknown band (mixed with the matting's) and the despill of F (the
//     screen's channel limited to the mean of the other two). Without a screen nothing of this runs.
//   - Temporal: the previous frame's alpha moved by the optical flow (roto_auto.h) is blended into the unknown band only
//     where the moved colors match (the flow is right) and the alphas are close (no real change), so the flicker of a
//     per-frame matting drops without dragging a moving edge.
//   - Export: straight RGBA in 16-bit PNG (sRGB) or premultiplied scene-linear RGBA in EXR.
// No UI here (also in the tests).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "roto_auto.h"

typedef enum RotoScreen { ROTO_SCREEN_NONE, ROTO_SCREEN_GREEN, ROTO_SCREEN_BLUE } RotoScreen;

typedef struct RotoCutoutParams {
    int screen;          // RotoScreen
    float screen_rgb[3]; // the screen's color (the clip's values 0..1); screen_rgb[0] < 0: estimated from the image
    float despill;       // 0..1, with a screen: how much of the screen's spill leaves F
} RotoCutoutParams;
void roto_cutout_params_default(RotoCutoutParams* p);

// F (w * h * 3, the clip's values 0..1) and optionally B (NULL: not wanted) of img under alpha (w * h, 0..1).
// False without memory.
bool roto_foreground(const RotoRGB* img, const float* alpha, float* fg, float* bg);

// The screen's color from the background pixels of img (alpha < 0.02, or all when alpha is NULL) whose strongest
// channel is the screen's: the median per channel. False when too few of them (rgb gets a typical screen color).
bool roto_screen_color(const RotoRGB* img, const float* alpha, int screen, float rgb[3]);

// The chroma help in the trimap's unknown band (trimap: ROTO_TRI_*): the alpha by the screen's dominance over the local
// background color (bg: the estimated B, w * h * 3; NULL: the screen color everywhere), mixed into alpha with weight
// `weight` (0..1) times how saturated the screen is. Known pixels unchanged. In place.
void roto_screen_alpha(const RotoRGB* img, const uint8_t* trimap, const float* bg, int screen, const float screen_rgb[3],
                       float weight, float* alpha);

// Despill of F (n pixels, 3 floats each) in place: the screen's channel down to the mean of the other two, by strength.
void roto_despill(float* fg, size_t n, int screen, float strength);

// The cutout's color: F of img under alpha, with a screen also despilled. fg: w * h * 3. False without memory.
bool roto_cutout(const RotoRGB* img, const float* alpha, const RotoCutoutParams* p, float* fg);

// The temporal stabilization of a frame's alpha (w * h, 0..1, in place) from the previous frame's (already steady)
// alpha: in the unknown band of trimap (NULL: where 0 < alpha < 1), by `strength` (0..1; 0 nothing). The flow from
// prev to cur at most ~flow_side pixels wide (0: 640). False without memory.
bool roto_matte_temporal(const RotoRGB* prev, const float* prev_alpha, const RotoRGB* cur, const uint8_t* trimap,
                         float strength, int flow_side, float* alpha);

// The temporal error of a matte against the truth between two frames (Erofeev et al. 2015, dtSSD):
// sqrt(sum ((a1 - a0) - (t1 - t0))^2 / pixels) * 100. mask: optional (nonzero: counted).
double roto_matte_dtssd(const float* a0, const float* a1, const float* t0, const float* t1, int w, int h,
                        const uint8_t* mask);

// The alpha-weighted color error of a foreground estimate in the edge (0 < truth alpha < 1): sum a |f - t|^2 / sum a
// (per channel mean). For the tests.
double roto_fg_error(const float* fg, const float* truth_fg, const float* alpha, int w, int h);

// One RGBA cutout image: fg (w * h * 3, sRGB-like 0..1, row 0 at the bottom) and alpha (w * h). format IMF_PNG: straight
// color at 16 bits; IMF_OPEN_EXR: premultiplied linear (the sRGB curve undone), half floats. False with err.
bool roto_cutout_write(const char* path, const float* fg, const float* alpha, int w, int h, int format, char* err,
                       size_t err_cap);

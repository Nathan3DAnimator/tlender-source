// Color management: Blender's view transforms (Standard, Filmic, AgX, Khronos PBR Neutral, Raw, Filmic Log, False
// Color), their looks, exposure and gamma, for the sRGB display. The math is the OpenColorIO chain of Blender's config
// (datafiles/colormanagement/config.ocio, the same in Blender 4.x and 5.x): its matrices, log2 allocations and the LUTs
// of the config (data/colormanagement/colormgmt_luts.bin, packed by tools/colormgmt_ref.py and embedded in the exe),
// with tetrahedral 3D and linear 1D interpolation like OCIO. Measured against Image.save_render of Blender 5.1
// (tests/data/colormgmt/ref.bin): within one 8-bit level.
#pragma once
#include <stdbool.h>
#include <stdint.h>

// RenderSettings.view_transform (the order is the .tlend's; Blender's names in cm_view_name)
typedef enum ViewTransform {
    VIEW_STANDARD = 0,
    VIEW_FILMIC = 1,
    VIEW_AGX = 2,
    VIEW_KHRONOS = 3, // Khronos PBR Neutral
    VIEW_RAW = 4,
    VIEW_FILMIC_LOG = 5,
    VIEW_FALSE_COLOR = 6,
    VIEW_ACES13 = 7, // ACES 1.3 and 2.0 (P5): the output transforms of Blender 5's config, baked (colormgmt.c)
    VIEW_ACES20 = 8,
    VIEW_COUNT
} ViewTransform;

// RenderSettings.look. The contrast looks are Filmic's (for every view but AgX and False Color) or AgX's ("Medium" is
// Filmic's Medium Contrast and AgX's Base Contrast); Punchy and Greyscale only exist for AgX and False Color.
typedef enum ViewLook {
    LOOK_NONE = 0,
    LOOK_VERY_HIGH,
    LOOK_HIGH,
    LOOK_MEDIUM_HIGH,
    LOOK_MEDIUM,
    LOOK_MEDIUM_LOW,
    LOOK_LOW,
    LOOK_VERY_LOW,
    LOOK_PUNCHY,
    LOOK_GREYSCALE,
    LOOK_COUNT
} ViewLook;

typedef struct ColorView {
    int transform; // ViewTransform
    int look;      // ViewLook (one the view does not have counts as None)
    float exposure; // stops, in scene linear before the view
    float gamma;    // display gamma after the view (Blender's; 1 = none)
} ColorView;

const char* cm_view_name(int transform);         // Blender's name ("AgX", "Khronos PBR Neutral")
int cm_view_from_name(const char* name);         // -1 when unknown
bool cm_view_has_look(int transform, int look);
// Blender's look identifier for the view ("None", "AgX - Punchy", "False Color - Base Contrast", "Low Contrast")
const char* cm_look_name(int transform, int look);
int cm_look_from_name(const char* name);         // any of those names; -1 when unknown
const char* cm_look_label(int transform, int look); // UI text (msgid: N_), "Base Contrast" for AgX's Medium

// One scene-linear Rec.709 color to display-encoded sRGB in [0, 1].
void cm_display(const ColorView* v, const float in[3], float out[3]);
// A whole image (RGB floats) to RGBA8 (alpha 255), rows `stride` pixels apart, on the thread pool. `fast` encodes
// through tables (the Rendered viewport; within one level of the exact one).
void cm_display_image_u8(const ColorView* v, const float* rgb, int w, int h, uint8_t* rgba, int stride, bool fast);
// The same to display-encoded floats in [0, 1] (RGB), for 16-bit and float files saved "as rendered".
void cm_display_image_f(const ColorView* v, const float* rgb, int w, int h, float* out);
// False if the embedded LUTs could not be read (the views then fall back to Standard).
bool cm_ready(void);
static inline bool cm_view_equal(const ColorView* a, const ColorView* b) {
    return a->transform == b->transform && a->look == b->look && a->exposure == b->exposure && a->gamma == b->gamma;
}

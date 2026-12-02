// Export Textures (Substance Painter's export window, no UI here): presets of output maps (like the .spexp files: a file
// name pattern, a format and bit depth, and what each output component takes: a channel's component, a converted value
// such as the DirectX normal or the glossiness, a baked mesh map, or a constant), channel packing (ORM...), dilation
// past the UV islands (none, N texels or infinite, by jump flooding) and one file per UDIM tile. The formats are
// imageout.h's (PNG 8/16, JPEG, Targa, TIFF, OpenEXR 16/32, BMP, WebP...).
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "texpaint.h"

struct Scene;

typedef enum TexExportSource {
    TES_NONE = 0,  // 0 (alpha: 1)
    TES_CONSTANT,  // `value`
    TES_CHANNEL,   // a channel's component (gray channels: any component is the value)
    TES_CONVERT,   // a converted value (TexExportConvert)
    TES_MESHMAP,   // a baked mesh map's component
} TexExportSource;

typedef enum TexExportConvert {
    TEC_NORMAL_OPENGL = 0, // the normal with the height, +Y up
    TEC_NORMAL_DIRECTX,    // green flipped
    TEC_GLOSSINESS,        // 1 - roughness
    TEC_DIFFUSE,           // base color times (1 - metallic): Specular/Glossiness
    TEC_SPECULAR,          // mix(0.04, base color, metallic)
    TEC_AO_MIXED,          // the AO channel times the baked AO
    TEC_HEIGHT_01,         // height remapped 0.5 + h / 2 (8-bit friendly)
    TEC_COUNT
} TexExportConvert;

typedef struct TexExportComp {
    uint8_t src;   // TexExportSource
    uint8_t id;    // channel / convert / mesh map
    uint8_t comp;  // 0 R, 1 G, 2 B
    float value;   // TES_CONSTANT
} TexExportComp;

#define TEX_EXPORT_MAX_MAPS 16

typedef struct TexExportMap {
    char pattern[128];     // "$mesh_$textureSet_BaseColor(.$udim)": $mesh, $textureSet, $udim; (...) only when its
                           // variables are not empty
    int components;        // 1 gray, 3 RGB, 4 RGBA
    TexExportComp comp[4];
    bool srgb;             // the values are display values (color maps): EXR gets them linearized
} TexExportMap;

typedef struct TexExportPreset {
    char id[48];
    char name[64];         // shown (a msgid for the built-in ones)
    int format;            // ImageFormat
    int depth;             // 8, 16, 32
    TexExportMap maps[TEX_EXPORT_MAX_MAPS];
    int count;
} TexExportPreset;

int texexport_preset_count(void);
const TexExportPreset* texexport_preset(int i);
const TexExportPreset* texexport_preset_find(const char* id); // NULL

typedef struct TexExportOptions {
    char folder[1024];
    int format;            // -1: the preset's
    int depth;             // 0: the preset's
    int padding;           // -1 infinite, 0 none, N texels
    int resolution;        // 0: the set's (else resampled: 128 .. 8192)
    unsigned set_mask;     // bit per texture set (0: all)
} TexExportOptions;

void texexport_options_default(TexExportOptions* o);
// The file name of a map (no folder, no extension).
void texexport_name(const char* pattern, const char* mesh, const char* set, int udim, char* out, size_t cap);
// Writes every map of the preset for the project's sets (and tiles). files: how many were written. False at the first
// error (err).
bool texexport_project(struct Scene* s, TexProject* p, const TexExportPreset* preset, const TexExportOptions* o, int* files,
                       char* err, size_t err_cap);
// One map of one tile as floats (components per texel, row 0 the bottom), dilated: the tests and the 2D view.
bool texexport_map_image(struct Scene* s, TexProject* p, TexSet* t, int tile, const TexExportMap* m, int padding, int res,
                         float** out, int* w, int* h);
// Fills the texels outside the islands (cov 0) with the nearest covered one's value (jump flooding), up to `padding`
// texels away (-1: everywhere). data: w x h x comps floats.
void texexport_dilate(float* data, int w, int h, int comps, const unsigned char* cov, int padding);

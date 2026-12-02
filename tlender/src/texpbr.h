// Importing a PBR material from loose textures (what Substance Painter exports, and the materials downloaded from
// ambientCG, Poly Haven, Quixel / Fab, Substance's .sbsar rendered to images...): each file goes to a channel by its
// name (BaseColor / Albedo / Diffuse, Roughness / Gloss (inverted), Metallic, Normal (OpenGL; DirectX when it is the
// only one), Height / Displacement / Bump, AO, Emissive, Opacity, Specular) and the packed maps by theirs
// (OcclusionRoughnessMetallic / ORM, Poly Haven's ARM: AO R, roughness G, metallic B; Unity's MaskMap: metallic R, AO G,
// smoothness A). A folder, the files themselves or a .zip (extracted). No UI; also in the tests.
#pragma once
#include <stdbool.h>
#include <stddef.h>

#include "texpaint.h"

#define TEXPBR_MAX_FILES 64
#define TEXPBR_PATH 1024

typedef struct TexPbrMap {
    int channel;       // TexChannel
    int image_channel; // 0 the color, 1..4 R, G, B, A (TexSource.image_channel)
    bool invert;       // gloss / smoothness into roughness
    bool directx;      // a DirectX normal map (green flipped)
} TexPbrMap;

// The channels a texture file feeds, by its name; 0 when none (previews and thumbnails too).
int texpbr_classify(const char* path, TexPbrMap* out, int cap);
// The material's name from its files (the shared start of the names without the channel and the resolution).
void texpbr_name(const char* const* files, int count, char* out, size_t cap);
// A fill with the files in their channels (the first file per channel wins; an OpenGL normal over a DirectX one).
// image_names: the sources keep only the file names (the files are packed next to the material), else full paths.
// Returns the channels set, 0 when no file matched.
int texpbr_fill(const char* const* files, int count, bool image_names, TexFill* fill);
// The image files of a path: a folder (and its subfolders, one level), an image, or a .zip extracted into extract_dir
// (made). Up to TEXPBR_MAX_FILES full paths into files; returns the count, -1 with err.
int texpbr_gather(const char* path, const char* extract_dir, char (*files)[TEXPBR_PATH], int cap, char* err, size_t err_cap);
// Whether a path is an image the importer reads (png, jpg/jpeg, tga, exr, hdr, bmp, tif/tiff).
bool texpbr_is_image(const char* path);

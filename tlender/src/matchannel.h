// The material channels Solid > Texture can show in place of the image (ViewShading.tex_channel): what feeds the main
// shader's Base Color, Metallic, Roughness... in a material's tree, found here and compiled per material into node
// programs by matpreview_build_channels (the 3D view runs them per pixel, like Material Preview). Like the texturing's
// channel view, for any tree: images, procedurals, mixes. No GPU, no ImGui: also in the tests.
#pragma once
#include <stdbool.h>

#include "nodes.h"

typedef enum MatChannel {
    MCH_IMAGE = 0,     // the image of the material's Image Texture (Blender's Texture color)
    MCH_BASE_COLOR,
    MCH_METALLIC,
    MCH_ROUGHNESS,
    MCH_NORMAL,        // the normal map's image (tangent space) when a Normal Map node feeds it, else the normal
    MCH_EMISSION,      // Emission Color times the constant Emission Strength
    MCH_ALPHA,
    MCH_AO,            // an Image Texture named / labeled / reading a file with "ao", "occlusion"... (1 without one)
    MCH_SPECULAR,      // Specular IOR Level
    MCH_TRANSMISSION,
    MCH_COAT,
    MCH_SUBSURFACE,
    MCH_HEIGHT,        // the Material Output's Displacement: the Displacement node's Height
    MCH_COUNT
} MatChannel;

const char* mat_channel_name(int ch); // msgid

// How the 3D view shows a channel's value: a color (linear: encoded to the display like an sRGB image), data (the
// value as it is: a non-color image's look) or a world normal (n * 0.5 + 0.5).
typedef enum MatChannelDisplay { MCH_SHOW_COLOR = 0, MCH_SHOW_DATA = 1, MCH_SHOW_NORMAL = 2 } MatChannelDisplay;

typedef struct MatChannelSource {
    int node, sock;    // the output that makes the value (node -1: a constant)
    float value[3];    // the constant (the socket's own value, or the channel's default)
    float scale;       // multiplies the value (the Emission Strength), 1 otherwise
    int display;       // MatChannelDisplay
} MatChannelSource;

// The main surface shader of a tree: the node behind the Material Output's Surface (through Mix and Add Shader, the
// first shader with inputs), -1 without one.
int mat_channel_shader(const NodeTree* t);
// What channel `ch` (not MCH_IMAGE) reads in tree t. NULL tree: the defaults of Blender's new material.
void mat_channel_source(const NodeTree* t, int ch, MatChannelSource* out);
// The value of a constant source as the view shows it (after the display transform), for the CPU-side tests.
void mat_channel_display_value(const MatChannelSource* s, const float v[3], float out[3]);

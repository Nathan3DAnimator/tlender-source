// The viewport's built-in lighting (Blender's studio lights, MatCaps and world HDRIs), made by code instead of files:
//  - MatCaps: images of a lit sphere seen from the front, looked up by the view-space normal (u = n.x, v = n.y). The
//    GPU keeps them in one texture array (layer = MatCap index) for Solid > MatCap; any other mode that wants a
//    MatCap (Sculpt) can draw with it: matcap_render gives the pixels, the renderer's shade pipelines read
//    ViewShading.light == SHADING_LIGHT_MATCAP and ViewShading.matcap.
//  - Studio lights: 4 directional lights fixed to the camera plus an ambient color (Blender's .sl files), for Solid >
//    Studio (wrapped Lambert + normalized Blinn-Phong, as Blender's workbench).
//  - World HDRIs for Material Preview: a sky / horizon / ground gradient plus up to STUDIO_HDRI_LOBES spherical
//    Gaussian lights (sun, windows, softboxes). Their blur and the GGX prefiltering are closed-form (a convolved
//    spherical Gaussian is another one), so the shader needs no textures.
// No GPU and no ImGui (also in the tests); the shaders (shaders/view.glsl) evaluate the same formulas.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "math3d.h"

// --- MatCaps ---
int matcap_count(void);
const char* matcap_name(int i); // msgid
// size x size RGBA8 texels (R in the low byte, opaque), row 0 at the top of the sphere (v = n.y = +1). Outside the
// disk the rim is extended (bilinear filtering at the silhouette stays on the sphere's colors).
void matcap_render(int i, int size, uint32_t* texels);
// One texel's color for a view-space unit normal (z toward the viewer), linear 0..1 (what matcap_render writes).
void matcap_shade(int i, vec3 n, float out[3]);

// --- Studio lights ---
typedef struct StudioLight {
    const char* name;        // msgid
    float dir[4][3];         // view space (x right, y up, z toward the viewer), toward the light
    float diffuse[4][3];
    float specular[4][3];
    float smooth[4];         // wrap of the Lambert term (0 hard, 1 soft)
    float ambient[3];
} StudioLight;
int studio_light_count(void);
const StudioLight* studio_light_get(int i); // clamped to a valid index
// Shades a view-space normal with a base color, specular color and roughness (Blender's workbench formulas).
void studio_light_shade(const StudioLight* l, vec3 n, const float base[3], const float spec[3], float roughness, float out[3]);

// --- World HDRIs ---
#define STUDIO_HDRI_LOBES 8
typedef struct StudioHdri {
    const char* name;        // msgid
    float sky[3], horizon[3], ground[3];
    int lobe_count;
    float lobe_dir[STUDIO_HDRI_LOBES][3]; // world (Z up), unit
    float lobe_col[STUDIO_HDRI_LOBES][3]; // amplitude
    float lobe_sharp[STUDIO_HDRI_LOBES];  // lambda
} StudioHdri;
int studio_hdri_count(void);
const StudioHdri* studio_hdri_get(int i); // clamped to a valid index
// A copy with the lobes turned about Z by `rotation` radians (the gradient doesn't change).
void studio_hdri_rotate(const StudioHdri* h, float rotation, StudioHdri* out);
// Radiance seen in a world direction, blurred by `blur` (0 sharp .. 1 very soft): the world background, and the
// prefiltered reflection for a roughness (blur = roughness^2).
void studio_hdri_eval(const StudioHdri* h, vec3 dir, float blur, float out[3]);
// Irradiance / pi around a world normal (the Lambert diffuse with albedo 1).
void studio_hdri_irradiance(const StudioHdri* h, vec3 n, float out[3]);

// --- Previews (the popover's grid) ---
// A preview sphere of size x size RGBA8 (row 0 at the top, transparent outside the disk): kind 0 a MatCap, 1 a
// studio light, 2 an HDRI (a chrome ball over its blurred world).
void studio_preview_render(int kind, int index, int size, uint32_t* texels);

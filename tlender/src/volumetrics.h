// Volumetric fog and volumetric lights: the settings (plain data, held by RenderSettings and LightSettings). The medium
// they describe is kernel_fog.h's, rendered by the path tracers (render_fog.c writes it into the kernel data) and by the
// Real-Time engine's froxels (rt_vol.c). Session R2 of the 0.08 wave.
#pragma once
#include <stdbool.h>

// Unreal's exponential height fog as a participating medium of the whole scene (World > Volumetric Fog).
typedef struct FogSettings {
    bool enabled;
    float density;      // extinction at the base height (1/m): Unreal's fog density, 0.02
    float height;       // base height (m)
    float falloff;      // 1/m: how fast it thins upward (0: the same at every height), 0.2
    float color[3];     // albedo: the share of the extinction that scatters (Unreal's albedo), white
    float anisotropy;   // Henyey-Greenstein g (Unreal's scattering distribution), 0.2: a little forward
    float emission[3];  // radiance it emits per unit of extinction (Unreal's emissive), black
    float start;        // m: no fog closer than this to the camera
    float distance;     // m: no fog farther than this from the camera (Unreal's cutoff), 1000
    float noise;        // 0..1: how much a 3D noise modulates the density (wisps), 0
    float noise_scale;  // m: size of the wisps, 4
    float wind[3];      // m/s: the noise moves with it
} FogSettings;

// A lamp's volumetric light (Light Properties > Volumetric): what it sends into the fog, and a light volume of its own
// like Cinema 4D's visible / volumetric lights (a sphere of `range`; a spot: inside its cone; an area light: in front).
typedef struct LightVolumetric {
    float scatter;      // what the lamp sends into the fog (Unreal's volumetric scattering intensity), 1
    bool enabled;       // its own light volume
    float density;      // scattering of the light volume (1/m), 0.1
    float range;        // radius of the light volume (m), 10
    float anisotropy;   // Henyey-Greenstein g, 0.3
    float noise;        // 0..1, 0
    float noise_scale;  // m, 0.5
    bool shadows;       // objects cut the beams (shadow rays), on
    float soft;         // 0..1: share of the radius over which it fades at the edge, 0.3
} LightVolumetric;

void fog_settings_defaults(FogSettings* f);
void light_volumetric_defaults(LightVolumetric* v);
bool light_volumetric_is_default(const LightVolumetric* v);
// "key=value ..." of the settings (the .tlend's "volfog" and "plvol" lines) and back; unknown keys are skipped.
void fog_settings_params(const FogSettings* f, char* out, unsigned cap);
void fog_settings_parse(FogSettings* f, const char* params);
void light_volumetric_params(const LightVolumetric* v, char* out, unsigned cap);
void light_volumetric_parse(LightVolumetric* v, const char* params);

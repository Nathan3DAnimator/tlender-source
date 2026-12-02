// Volumetric fog and the lamps' volumetric records in the render scene (render.c's scene build): kernel_fog.h's KFOG_*
// record and one KLV_* record per lamp (in the order of render_lights_write_lamps), at the end of the kfloats. The
// Real-Time engine fills the same records (rt_vol.c) from render_fog_record / render_lvol_record.
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "kernel/kernel_fog.h"
#include "render_light.h"

struct RenderCamera;

// The fog takes part in renders: enabled, with density and a region.
bool render_fog_active(const Scene* s);
// Lamp object o's record (KLV_SIZE floats); false: the default one (it sends its light into the fog, no light volume).
bool render_lvol_record(const Object* o, float* rec);
// The fog's record (KFOG_SIZE floats) around `center` (the scene camera) at time `seconds` (its noise's wind).
void render_fog_record(const Scene* s, vec3 center, float seconds, float* rec);
// kfloats the fog and the lamps' records need (0: none).
int render_fog_floats(const Scene* s, const RenderLights* rl);
// Writes them at f + off: KD_FOG_OFFSET, KD_LVOL_OFFSET and the flags KD_FLAG_FOG / KD_FLAG_LVOL (with them the light
// extra feature compiles the fog in; Render X's irradiance cache is turned off, as with volumes).
void render_fog_write(const Scene* s, const RenderLights* rl, vec3 center, float* f, uint32_t off, float* kd);
// The same from settings (the Real-Time engine's fog may be the World's volume).
void render_fog_record_settings(const FogSettings* g, vec3 center, float seconds, float* rec);

// The World's Volume (World Output > Volume: Principled Volume, Volume Scatter / Absorption...) as the fog when it is
// one homogeneous medium: its extinction (the channels' mean), albedo, anisotropy and emission, no height falloff, no
// distance limit. Cached by the tree's values (main thread). False without a World volume or when it varies in space.
// The path tracers render the World volume as it is (KD_WORLD_VOLUME); the Real-Time engine draws it as this fog.
bool render_world_fog(const Scene* s, FogSettings* out);
// The fog the Real-Time engine draws: the scene's Volumetric Fog when on, else the World's volume as fog.
bool rt_fog_settings(const Scene* s, FogSettings* out);

// The lights' part of the render scene (render.c's scene build): lamp records with the Lighting session's settings
// (light.h: temperature, exposure, normalize, spread, IES, gobo, portals, shadows), light and shadow linking sets,
// light channels (light groups, the light mixer) and the IES tables, all in kfloats (kernel_types.h).
#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "light.h"
#include "scene.h"

typedef struct RenderLights {
    bool live;               // a channel per light, rendered white (the Rendered viewport's live mix)
    LightLinkSets links;
    LightAovMap aov;
    int* channel;            // per object: its light channel, -1
    int* gobo;               // per object: the image of its gobo (render.c's image table), -1
    int* ies_rel;            // per object: its IES table, relative to the tables' start, -1
    float* ies_scale;        // per object: what its table was scaled by (1 / peak when normalized)
    int floats;              // kfloats of the tables
    int nlamps;              // lamps the render has (render_light_included)
    bool any_extra, any_portal;
    bool vol_aov;            // one more channel after the light channels: the volume AOV (S36; final renders only)
} RenderLights;

typedef int (*RenderImageIdFn)(void* user, const char* path, int kind);
// Prepares what the lamps need. image_id adds the gobos to the render's image table (render.c's image_table_id).
bool render_lights_prepare(const Scene* s, bool live, RenderLights* rl, RenderImageIdFn image_id, void* image_user);
void render_lights_free(RenderLights* rl);
// Does light object i take part in the render: on (or a live channel), and soloed when some light is.
bool render_light_included(const Scene* s, const RenderLights* rl, int i);
// Writes the IES tables at f + off.
void render_lights_write_tables(const Scene* s, const RenderLights* rl, float* f, uint32_t off);
// Writes the lamp records (light_off + li * KL_SIZE) and their CDF weights (cdf_off), the KD fields and flags of the
// lighting (KD_LG_*, KD_FLAG_LIGHT_EXTRA...); returns the lamps written (rl->nlamps). tables_off: where
// render_lights_write_tables wrote. world: the World's radiance (portals' power). scene_r2: the scene's squared radius
// (suns' power).
int render_lights_write_lamps(const Scene* s, const RenderLights* rl, float* f, float* kd, uint32_t light_off, uint32_t cdf_off,
                              uint32_t tables_off, vec3 world, float scene_r2, double* power_sum);
// The lighting fields of the World's background light (KLIGHT_BACKGROUND): no linking, the World's channel.
void render_lights_write_background(const struct Scene* s, const RenderLights* rl, float* l);
// The lighting fields of an emissive triangle's record (its object's channel and linking).
void render_lights_write_triangle(const RenderLights* rl, float* l, int object);
// The objects' light sets (KOBJ_LIGHT_SET, KOBJ_SHADOW_SET).
void render_lights_write_objects(const RenderLights* rl, float* f, uint32_t obj_off, int nobj);

// The lights' part of the render scene (render_light.h). Cycles' conventions (kernel_types.h) with Blender's light
// settings: power x 2^exposure, color x the temperature's blackbody, Normalize off (area: radiance P / pi; points and
// spots with a radius: P / pi over the sphere; suns with an angle: the disk's radiance S), the spread of area lights
// (Cycles' tan_half_spread and normalize_spread), IES profiles, gobos, portals.
#include "render_light.h"
#include "render_layers.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "image.h"
#include "kernel/kernel_types.h"
#include "sky.h"
#include "world.h"

static void kput3(float* f, int at, vec3 v) {
    f[at] = v.x;
    f[at + 1] = v.y;
    f[at + 2] = v.z;
}
static void kput_int(float* f, int at, int v) { memcpy(&f[at], &v, sizeof v); }
static int kget_int(const float* f, int at) {
    int v;
    memcpy(&v, &f[at], sizeof v);
    return v;
}
static float lum(vec3 c) { return 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z; }

static bool any_solo(const Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_LIGHT && s->objects[i].lx.solo) return true;
    return false;
}

bool render_light_included(const Scene* s, const RenderLights* rl, int i) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_LIGHT) return false;
    // Portals sample a World of one color (KD_WORLD): a World of nodes has the background light and its importance
    // map, and evaluating its shader at a portal sample would be another shader call site in the kernel
    float wrgb[3];
    if (o->lx.portal && o->light_type == LIGHT_AREA && !world_constant_radiance(&s->world, &s->render, wrgb)) return false;
    if (rl && rl->channel && rl->live && rl->channel[i] >= 0) return true; // a live channel: its mix turns it on and off
    return object_renders(o) && (o->lx.portal || !any_solo(s) || o->lx.solo);
}

bool render_lights_prepare(const Scene* s, bool live, RenderLights* rl, RenderImageIdFn image_id, void* image_user) {
    memset(rl, 0, sizeof *rl);
    rl->live = live;
    size_t n = (size_t)(s->object_count ? s->object_count : 1);
    rl->channel = malloc(n * sizeof(int));
    rl->gobo = malloc(n * sizeof(int));
    rl->ies_rel = malloc(n * sizeof(int));
    rl->ies_scale = malloc(n * sizeof(float));
    if (!rl->channel || !rl->gobo || !rl->ies_rel || !rl->ies_scale || !lighting_link_sets(s, &rl->links)) {
        render_lights_free(rl);
        return false;
    }
    lighting_aov_plan(s, live, &rl->aov);
    rl->vol_aov = !live && s->view_layers && s->view_layers->pass_volume;
    for (int i = 0; i < s->object_count; i++) {
        rl->channel[i] = -1;
        rl->gobo[i] = -1;
        rl->ies_rel[i] = -1;
        rl->ies_scale[i] = 1.0f;
    }
    if (rl->aov.mode == LMIX_LIGHTS) {
        for (int c = 0; c < rl->aov.count; c++) rl->channel[rl->aov.object[c]] = c;
    } else if (rl->aov.mode == LMIX_GROUPS) {
        for (int i = 0; i < s->object_count; i++) {
            int g = s->objects[i].lx.group - 1;
            for (int c = 0; g >= 0 && c < rl->aov.count; c++)
                if (rl->aov.group[c] == g) rl->channel[i] = c;
        }
    }
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!render_light_included(s, rl, i)) continue;
        rl->nlamps++;
        const LightSettings* lx = &o->lx;
        if (lx->portal && o->light_type == LIGHT_AREA) {
            rl->any_portal = true;
            continue;
        }
        if (!lx->cast_shadow || (o->light_type == LIGHT_AREA && lx->spread < TL_PI - 1e-4f)) rl->any_extra = true;
        const char* gobo = lighting_file_path(s, lx->gobo);
        if (gobo && image_id) {
            rl->gobo[i] = image_id(image_user, gobo, IMAGE_TEXELS_OPAQUE);
            if (rl->gobo[i] >= 0) rl->any_extra = true;
        }
        const char* ies = o->light_type != LIGHT_SUN ? lighting_file_path(s, lx->ies) : NULL;
        const IesProfile* p = ies ? lighting_ies_get(ies) : NULL;
        if (p) {
            rl->ies_rel[i] = rl->floats;
            rl->ies_scale[i] = lx->ies_normalize && p->peak > 0.0f ? 1.0f / p->peak : 1.0f;
            rl->floats += ies_table_size(p);
            rl->any_extra = true;
        }
    }
    return true;
}

void render_lights_free(RenderLights* rl) {
    lighting_link_sets_free(&rl->links);
    free(rl->channel);
    free(rl->gobo);
    free(rl->ies_rel);
    free(rl->ies_scale);
    memset(rl, 0, sizeof *rl);
}

void render_lights_write_tables(const Scene* s, const RenderLights* rl, float* f, uint32_t off) {
    for (int i = 0; i < s->object_count; i++) {
        if (rl->ies_rel[i] < 0) continue;
        const IesProfile* p = lighting_ies_get(lighting_file_path(s, s->objects[i].lx.ies));
        if (p) ies_table_write(p, f + off + rl->ies_rel[i], rl->ies_scale[i]);
    }
}

// Mean of a profile's table (normalized or not), for the light's share of the power.
static float ies_mean(const IesProfile* p, float scale) {
    double sum = 0.0;
    int n = p->h_count * p->v_count;
    for (int i = 0; i < n; i++) sum += p->value[i];
    return n ? (float)(sum / n) * scale : 1.0f;
}

// The World's light channel (its light group), -1: none.
static int world_channel(const Scene* s, const RenderLights* rl) {
    if (rl->aov.mode != LMIX_GROUPS || s->lighting.world_group <= 0) return -1;
    for (int c = 0; c < rl->aov.count; c++)
        if (rl->aov.group[c] == s->lighting.world_group - 1) return c;
    return -1;
}

int render_lights_write_lamps(const Scene* s, const RenderLights* rl, float* f, float* kd, uint32_t light_off, uint32_t cdf_off,
                              uint32_t tables_off, vec3 world, float scene_r2, double* power_sum) {
    int li = 0, flags = kget_int(kd, KD_FLAGS);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (!render_light_included(s, rl, i)) continue;
        const LightSettings* lx = &o->lx;
        float* l = f + light_off + li * KL_SIZE;
        mat4 m = object_matrix(o);
        float c3[3];
        lighting_light_color(o, c3);
        vec3 col = v3(c3[0], c3[1], c3[2]);
        float tint[3]; // a sun the World's sky follows: the atmosphere's color at its elevation (sky.h)
        if (sky_lamp_tint(s, i, tint)) col = v3(col.x * tint[0], col.y * tint[1], col.z * tint[2]);
        float pw = lighting_light_power(o);
        int ch = rl->channel[i];
        if (rl->live && ch >= 0 && rl->aov.mode == LMIX_LIGHTS) { // rendered white at its reference: the mix colors it
            col = v3(1.0f, 1.0f, 1.0f);
            pw = rl->aov.ref[ch][0];
        }
        vec3 ax = v3(m.m[0], m.m[1], m.m[2]), ay = v3(m.m[4], m.m[5], m.m[6]);
        vec3 dir = v3_scale(v3_norm(v3(m.m[8], m.m[9], m.m[10])), -1.0f); // lights point down their local -Z
        int type = o->light_type >= LIGHT_POINT && o->light_type <= LIGHT_AREA ? o->light_type : LIGHT_POINT;
        bool portal = lx->portal && type == LIGHT_AREA;
        float p = 0.0f; // emitted power, turned into the CDF by the caller
        kput_int(l, KL_TYPE, type); // LightType values are the kernel's KLIGHT_*
        if (type != LIGHT_POINT) flags |= KD_FLAG_LAMPS;
        kput3(l, KL_POS, object_world_pos(o));
        kput3(l, KL_DIR, dir);
        kput3(l, KL_AXIS_U, v3_norm(ax)); // the frame of IES profiles and gobos (area lights: their edges, below)
        kput3(l, KL_AXIS_V, v3_norm(ay));
        if (type == LIGHT_POINT || type == LIGHT_SPOT) {
            vec3 strength = v3_scale(col, pw / (4.0f * TL_PI)); // radiant intensity P / (4 pi) W/sr
            float r = o->light_radius > 0.0f ? o->light_radius : 0.0f;
            if (!lx->normalize && r > 0.0f) strength = v3_scale(col, pw * r * r); // the sphere's radiance P / pi
            kput3(l, KL_STRENGTH, strength);
            l[KL_RADIUS] = r;
            p = lum(strength) * 4.0f * TL_PI;
            if (type == LIGHT_SPOT) {
                double half = 0.5 * fmax(fmin(o->light_spot_size, TL_PI), TL_DEG2RAD(1.0f));
                float omc = (float)(2.0 * sin(0.5 * half) * sin(0.5 * half));
                float blend = o->light_spot_blend < 0.0f ? 0.0f : o->light_spot_blend > 1.0f ? 1.0f : o->light_spot_blend;
                l[KL_COS_HALF] = (float)cos(half);
                l[KL_SPOT_SMOOTH] = blend > 0.0f ? 1.0f / (omc * blend) : 0.0f;
                p *= 0.5f * omc; // the cone's share of the sphere
            }
        } else if (type == LIGHT_SUN) {
            double half = 0.5 * fmax(fmin(o->light_angle, TL_DEG2RAD(179.0f)), 0.0);
            vec3 irradiance = v3_scale(col, pw);
            l[KL_COS_HALF] = (float)cos(half);
            l[KL_ONE_MINUS_COS] = (float)(2.0 * sin(0.5 * half) * sin(0.5 * half));
            // A disk of radiance S / (pi sin^2) gives irradiance S on a surface facing it (Normalize off: radiance S).
            kput3(l, KL_STRENGTH, half > 0.0 && lx->normalize ? v3_scale(irradiance, (float)(1.0 / (TL_PI * sin(half) * sin(half))))
                                                               : irradiance);
            p = lum(irradiance) * TL_PI * scene_r2;
        } else {
            bool square = o->light_shape == AREA_SQUARE || o->light_shape == AREA_DISK;
            bool ellipse = o->light_shape == AREA_DISK || o->light_shape == AREA_ELLIPSE;
            vec3 u = v3_scale(ax, fmaxf(o->light_size, 0.0f));
            vec3 v = v3_scale(ay, fmaxf(square ? o->light_size : o->light_size_y, 0.0f));
            vec3 n = v3_cross(u, v);
            float area = v3_len(n) * (ellipse ? 0.25f * TL_PI : 1.0f);
            kput3(l, KL_AXIS_U, u);
            kput3(l, KL_AXIS_V, v);
            kput3(l, KL_DIR, v3_scale(v3_norm(n), -1.0f));
            kput_int(l, KL_ELLIPSE, ellipse ? 1 : 0);
            l[KL_AREA] = area;
            // One-sided Lambertian emitter of radiance P / (pi A): it emits exactly P (Normalize off: P / pi).
            float den = lx->normalize ? TL_PI * area : TL_PI;
            kput3(l, KL_STRENGTH, area > 1e-12f ? v3_scale(col, pw / den) : v3_zero());
            p = area > 1e-12f ? lum(col) * pw * (lx->normalize ? 1.0f : area) : 0.0f;
            if (portal) p = lum(world) * TL_PI * area; // what the World sends through it
            if (lx->spread < TL_PI - 1e-4f && !portal) { // Cycles' spread: a cone of the light's normal
                float h = 0.5f * fmaxf(lx->spread, 0.0f);
                float t = tanf(h);
                l[KL_SPREAD_TAN] = t;
                l[KL_SPREAD_NORM] = h > 0.05f ? 1.0f / (t - h) : 3.0f / (h * h * h);
            }
        }
        // Lighting extras
        int lf = 0;
        if (portal) lf |= KLF_PORTAL;
        if (!lx->cast_shadow) lf |= KLF_NO_SHADOW;
        if (type == LIGHT_AREA && !portal && lx->spread < TL_PI - 1e-4f) lf |= KLF_SPREAD;
        const char* gpath = lighting_file_path(s, lx->gobo);
        if (gpath && !lighting_gobo_is_key(gpath)) lf |= KLF_GOBO_SRGB;
        kput_int(l, KL_FLAGS, lf);
        kput_int(l, KL_GROUP, ch);
        kput_int(l, KL_LINK, (int)rl->links.light_mask[i]);
        kput_int(l, KL_SHADOW_LINK, (int)rl->links.shadow_mask[i]);
        kput_int(l, KL_IES, rl->ies_rel[i] >= 0 ? (int)tables_off + rl->ies_rel[i] : -1);
        kput_int(l, KL_GOBO, rl->gobo[i]);
        l[KL_GOBO_SCALE] = lx->gobo_scale > 1e-6f ? lx->gobo_scale : 1e-6f;
        l[KL_GOBO_ROT] = lx->gobo_rotation;
        if (rl->ies_rel[i] >= 0) { // the profile's share of the power
            const IesProfile* ip = lighting_ies_get(lighting_file_path(s, lx->ies));
            if (ip) p *= ies_mean(ip, rl->ies_scale[i]);
        }
        f[cdf_off + li] = fmaxf(p, 0.0f);
        *power_sum += fmaxf(p, 0.0f);
        li++;
    }
    if (rl->any_extra) flags |= KD_FLAG_LIGHT_EXTRA;
    if (rl->any_portal) flags |= KD_FLAG_PORTALS;
    if (rl->links.any_light) flags |= KD_FLAG_LINKING;
    if (rl->links.any_shadow) flags |= KD_FLAG_SHADOW_LINKING;
    if (rl->aov.count > 0 || rl->vol_aov) flags |= KD_FLAG_LIGHTGROUPS;
    kput_int(kd, KD_FLAGS, flags);
    kput_int(kd, KD_LG_COUNT, rl->aov.count + (rl->vol_aov ? 1 : 0)); // the volume AOV's channel comes last
    kput_int(kd, KD_AOV_VOLUME, rl->vol_aov ? rl->aov.count : -1);
    kput_int(kd, KD_LG_WORLD, world_channel(s, rl));
    return li;
}

void render_lights_write_background(const Scene* s, const RenderLights* rl, float* l) {
    render_lights_write_triangle(rl, l, -1); // lights every object, shadowed by every object
    kput_int(l, KL_GROUP, world_channel(s, rl));
}

void render_lights_write_triangle(const RenderLights* rl, float* l, int object) {
    kput_int(l, KL_FLAGS, 0);
    kput_int(l, KL_GROUP, rl->aov.mode == LMIX_GROUPS && object >= 0 ? rl->channel[object] : -1);
    kput_int(l, KL_LINK, object >= 0 ? (int)rl->links.light_mask[object] : -1);
    kput_int(l, KL_SHADOW_LINK, object >= 0 ? (int)rl->links.shadow_mask[object] : -1);
    kput_int(l, KL_IES, -1);
    kput_int(l, KL_GOBO, -1);
}

void render_lights_write_objects(const RenderLights* rl, float* f, uint32_t obj_off, int nobj) {
    for (int i = 0; i < nobj; i++) {
        float* g = f + obj_off + i * KOBJ_SIZE;
        kput_int(g, KOBJ_LIGHT_SET, rl->links.light_set[i]);
        kput_int(g, KOBJ_SHADOW_SET, rl->links.shadow_set[i]);
    }
}

// Light presets and lighting rigs (light.h): photographers' modifiers (softbox, strip box, octa box, ring light,
// fresnel spot, window, practical lamp, suns, a sky portal) and the classic setups (three-point, Rembrandt,
// butterfly / paramount, split, loop, product, portrait, outdoor). Powers aim at an illuminance on the subject that
// reads well with the default view (AgX, exposure 0).
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "collection.h"
#include "i18n.h"
#include "light.h"
#include "scene.h"

static const char* const k_preset_names[LPRESET_COUNT] = {
    N_("Softbox"), N_("Strip box"), N_("Octa box"), N_("Luz de anel"), N_("Holofote fresnel"), N_("Luz de janela"),
    N_("Luz prática (2700 K)"), N_("Sol da hora dourada"), N_("Sol do meio-dia"), N_("Portal do céu"), N_("Luz divina"),
};
static const char* const k_preset_objects[LPRESET_COUNT] = {
    "Softbox", "Stripbox", "Octabox", "RingLight", "Fresnel", "WindowLight", "Practical", "SunGolden", "SunNoon", "SkyPortal", "GodRays",
};

const char* lighting_preset_name(int p) { return p >= 0 && p < LPRESET_COUNT ? k_preset_names[p] : ""; }

static const char* const k_rig_names[LRIG_COUNT] = {
    N_("Três pontos"), N_("Rembrandt"), N_("Borboleta (paramount)"), N_("Split"), N_("Loop"), N_("Produto"),
    N_("Retrato"), N_("Externo (sol e céu)"),
};
static const char* const k_rig_desc[LRIG_COUNT] = {
    N_("Principal, preenchimento e contraluz: o ponto de partida clássico."),
    N_("Principal alta a 45 graus e pouco preenchimento: o triângulo de luz sob o olho."),
    N_("Principal alta na frente e preenchimento por baixo: a sombra em borboleta sob o nariz."),
    N_("Principal a 90 graus: metade do rosto na luz, metade na sombra."),
    N_("Principal a 30-45 graus, um pouco acima: a sombra do nariz em laço."),
    N_("Dois strip boxes nos lados, um softbox em cima e um contraluz: produto sobre a mesa."),
    N_("Octa box principal, preenchimento grande, luz de cabelo e luz de fundo."),
    N_("Sol baixo e quente com o preenchimento azulado do céu."),
};
static const char* const k_rig_objects[LRIG_COUNT] = {
    "ThreePoint", "Rembrandt", "Butterfly", "Split", "Loop", "Product", "Portrait", "Outdoor",
};

const char* lighting_rig_name(int r) { return r >= 0 && r < LRIG_COUNT ? k_rig_names[r] : ""; }
const char* lighting_rig_description(int r) { return r >= 0 && r < LRIG_COUNT ? k_rig_desc[r] : ""; }

// A light of the given type and settings at `at`, aimed at `target`; returns its index.
static int add_light(Scene* s, const char* name, int type, vec3 at, const vec3* target) {
    int i = scene_add_light_type(s, at, type);
    if (i < 0) return -1;
    Object* o = &s->objects[i];
    if (name) scene_rename_object(s, i, name);
    if (target) lighting_aim(s, i, target);
    (void)o;
    return i;
}

// Power for an illuminance E (W/m^2) on a point at distance d facing the light: points and spots E = P / (4 pi d^2);
// an area light seen face on E ~ P / (pi d^2) (its radiance P / (pi A) over the solid angle A / d^2).
static float power_for(int type, float E, float d) {
    if (type == LIGHT_AREA) return E * TL_PI * d * d;
    if (type == LIGHT_SUN) return E;
    return E * 4.0f * TL_PI * d * d;
}

static int add_gobo(Scene* s, int pattern, int count, float softness) {
    char key[64];
    lighting_gobo_key(key, sizeof key, pattern, count, softness);
    int f = lighting_file_add(&s->lighting, key, LIGHT_FILE_GOBO);
    return f >= 0 ? f + 1 : 0;
}

int lighting_add_preset(Scene* s, int preset, vec3 at, const vec3* target) {
    if (preset < 0 || preset >= LPRESET_COUNT) return -1;
    static const int types[LPRESET_COUNT] = { LIGHT_AREA, LIGHT_AREA, LIGHT_AREA, LIGHT_AREA, LIGHT_SPOT, LIGHT_AREA,
                                              LIGHT_POINT, LIGHT_SUN,  LIGHT_SUN,  LIGHT_AREA, LIGHT_SPOT };
    int type = types[preset];
    int i = add_light(s, k_preset_objects[preset], type, at, target);
    if (i < 0) return -1;
    Object* o = &s->objects[i];
    float d = target ? v3_len(v3_sub(*target, at)) : 3.0f;
    if (d < 0.5f) d = 0.5f;
    LightSettings* lx = &o->lx;
    switch (preset) {
    case LPRESET_SOFTBOX:
        o->light_size = 1.0f;
        lx->spread = TL_DEG2RAD(60.0f);
        o->light_power_w = power_for(type, 10.0f, d);
        break;
    case LPRESET_STRIPBOX:
        o->light_shape = AREA_RECTANGLE;
        o->light_size = 0.3f;
        o->light_size_y = 1.5f;
        lx->spread = TL_DEG2RAD(50.0f);
        o->light_power_w = power_for(type, 6.0f, d);
        break;
    case LPRESET_OCTABOX:
        o->light_shape = AREA_DISK;
        o->light_size = 1.5f;
        lx->spread = TL_DEG2RAD(90.0f);
        o->light_power_w = power_for(type, 10.0f, d);
        break;
    case LPRESET_RING:
        o->light_shape = AREA_DISK;
        o->light_size = 0.6f;
        lx->gobo = add_gobo(s, GOBO_RING, 4, 0.05f);
        o->light_power_w = power_for(type, 8.0f, d) * 2.0f; // the ring passes about half the disk
        break;
    case LPRESET_SPOT_FRESNEL:
        o->light_spot_size = TL_DEG2RAD(30.0f);
        o->light_spot_blend = 0.05f;
        o->light_radius = 0.02f;
        o->light_power_w = power_for(type, 12.0f, d);
        break;
    case LPRESET_WINDOW:
        o->light_shape = AREA_RECTANGLE;
        o->light_size = 1.2f;
        o->light_size_y = 1.6f;
        lx->gobo = add_gobo(s, GOBO_WINDOW, 3, 0.02f);
        lx->spread = TL_DEG2RAD(25.0f);
        lx->use_temperature = true;
        lx->temperature = 5600.0f;
        o->light_power_w = power_for(type, 20.0f, d);
        break;
    case LPRESET_GOD_RAYS: // S31: shafts of light one can see (the lamp's own light volume), broken by leaves
        o->light_spot_size = TL_DEG2RAD(38.0f);
        o->light_spot_blend = 0.35f;
        o->light_radius = 0.05f;
        lx->gobo = add_gobo(s, GOBO_LEAVES, 5, 0.12f);
        lx->use_temperature = true;
        lx->temperature = 4800.0f;
        o->light_power_w = power_for(type, 30.0f, d) * 2.5f; // the leaves pass less than half
        lx->vol.enabled = true;
        lx->vol.density = 0.12f;
        lx->vol.range = d * 1.6f;
        lx->vol.anisotropy = 0.45f;
        lx->vol.noise = 0.2f;
        lx->vol.noise_scale = 0.8f;
        lx->vol.shadows = true;
        lx->vol.soft = 0.4f;
        break;
    case LPRESET_PRACTICAL:
        o->light_radius = 0.05f;
        lx->use_temperature = true;
        lx->temperature = 2700.0f;
        o->light_power_w = 40.0f;
        break;
    case LPRESET_SUN_GOLDEN:
        o->light_angle = TL_DEG2RAD(2.0f);
        lx->use_temperature = true;
        lx->temperature = 3400.0f;
        o->light_power_w = 3.0f;
        if (!target) o->rot = v3(TL_DEG2RAD(78.0f), 0.0f, TL_DEG2RAD(30.0f)); // 12 degrees over the horizon
        break;
    case LPRESET_SUN_NOON:
        lx->use_temperature = true;
        lx->temperature = 5800.0f;
        o->light_power_w = 6.0f;
        if (!target) o->rot = v3(TL_DEG2RAD(20.0f), 0.0f, TL_DEG2RAD(30.0f));
        break;
    case LPRESET_SKY_PORTAL:
        o->light_shape = AREA_RECTANGLE;
        o->light_size = 1.5f;
        o->light_size_y = 1.5f;
        lx->portal = true;
        break;
    }
    return i;
}

typedef struct RigLight {
    const char* name;  // object and light group name
    int type, shape;
    float az, el;      // degrees: azimuth from the view direction (positive towards the view's left), elevation
    float dist;        // multiples of the subject radius
    float sx, sy;      // area size in radii (sy: rectangles), spot size in degrees
    float spread;      // degrees (180: none)
    float E;           // illuminance on the subject (W/m^2)
    float temp;        // Kelvin, 0: plain white
    float tint[3];     // color (0 0 0: white)
} RigLight;

#define RIG_MAX 5
static const RigLight k_rigs[LRIG_COUNT][RIG_MAX] = {
    [LRIG_THREE_POINT] = { { "Key", LIGHT_AREA, AREA_SQUARE, 45, 30, 3.0f, 1.2f, 0, 120, 8.0f, 0, { 0 } },
                           { "Fill", LIGHT_AREA, AREA_SQUARE, -60, 15, 3.5f, 2.0f, 0, 180, 2.8f, 0, { 0 } },
                           { "Rim", LIGHT_AREA, AREA_RECTANGLE, 160, 40, 3.0f, 0.3f, 1.5f, 60, 8.0f, 0, { 0 } } },
    [LRIG_REMBRANDT] = { { "Key", LIGHT_AREA, AREA_SQUARE, 45, 45, 3.0f, 1.0f, 0, 90, 9.0f, 0, { 0 } },
                         { "Fill", LIGHT_AREA, AREA_SQUARE, -45, 10, 3.5f, 2.0f, 0, 180, 1.3f, 0, { 0 } } },
    [LRIG_BUTTERFLY] = { { "Key", LIGHT_AREA, AREA_DISK, 0, 45, 3.0f, 1.5f, 0, 90, 9.0f, 0, { 0 } },
                         { "Fill", LIGHT_AREA, AREA_RECTANGLE, 0, -20, 2.5f, 1.5f, 0.5f, 180, 2.7f, 0, { 0 } } },
    [LRIG_SPLIT] = { { "Key", LIGHT_AREA, AREA_SQUARE, 90, 10, 3.0f, 1.2f, 0, 90, 9.0f, 0, { 0 } },
                     { "Fill", LIGHT_AREA, AREA_SQUARE, -90, 10, 4.0f, 2.0f, 0, 180, 0.4f, 0, { 0 } } },
    [LRIG_LOOP] = { { "Key", LIGHT_AREA, AREA_SQUARE, 35, 30, 3.0f, 1.2f, 0, 90, 9.0f, 0, { 0 } },
                    { "Fill", LIGHT_AREA, AREA_SQUARE, -50, 10, 3.5f, 2.0f, 0, 180, 2.7f, 0, { 0 } },
                    { "Rim", LIGHT_AREA, AREA_RECTANGLE, 180, 30, 3.0f, 0.3f, 1.5f, 60, 6.3f, 0, { 0 } } },
    [LRIG_PRODUCT] = { { "StripL", LIGHT_AREA, AREA_RECTANGLE, 100, 10, 2.5f, 0.3f, 2.5f, 50, 6.0f, 0, { 0 } },
                       { "StripR", LIGHT_AREA, AREA_RECTANGLE, -100, 10, 2.5f, 0.3f, 2.5f, 50, 6.0f, 0, { 0 } },
                       { "Top", LIGHT_AREA, AREA_SQUARE, 0, 85, 2.5f, 2.0f, 0, 120, 6.0f, 0, { 0 } },
                       { "Back", LIGHT_AREA, AREA_SQUARE, 180, 20, 3.0f, 1.5f, 0, 90, 3.0f, 0, { 0 } } },
    [LRIG_PORTRAIT] = { { "Key", LIGHT_AREA, AREA_DISK, 35, 25, 3.0f, 2.0f, 0, 120, 9.0f, 5600, { 0 } },
                        { "Fill", LIGHT_AREA, AREA_RECTANGLE, -50, 0, 3.0f, 2.0f, 3.0f, 180, 2.2f, 0, { 0 } },
                        { "Hair", LIGHT_SPOT, 0, 160, 60, 3.0f, 30.0f, 0, 180, 7.2f, 0, { 0 } },
                        { "Background", LIGHT_SPOT, 0, 180, 5, -1.5f, 60.0f, 0, 180, 4.0f, 0, { 0 } } },
    [LRIG_OUTDOOR] = { { "Sun", LIGHT_SUN, 0, 60, 35, 0, 0, 0, 180, 4.0f, 5600, { 0 } },
                       { "Sky", LIGHT_AREA, AREA_SQUARE, -120, 60, 6.0f, 6.0f, 0, 180, 1.2f, 0, { 0.6f, 0.75f, 1.0f } } },
};

static int group_for(Scene* s, const char* name) {
    int g = lighting_group_find(&s->lighting, name);
    if (g < 0) g = lighting_group_add(&s->lighting, name);
    return g >= 0 ? g + 1 : 0;
}

int lighting_add_rig(Scene* s, int rig, vec3 c, float r, vec3 view_dir, int* out, int cap) {
    if (rig < 0 || rig >= LRIG_COUNT) return 0;
    if (!(r > 1e-3f)) r = 1.0f;
    vec3 f = v3(view_dir.x, view_dir.y, 0.0f); // towards the viewer, horizontal
    if (v3_len(f) < 1e-6f) f = v3(0, -1, 0);
    f = v3_norm(f);
    vec3 side = v3_norm(v3_cross(f, v3(0, 0, 1))); // the viewer's left (seen from the viewer): positive azimuths go there
    int coll = scene_colls_ensure(s) ? scene_coll_new(s, 0, k_rig_objects[rig]) : -1;
    int n = 0;
    for (int k = 0; k < RIG_MAX; k++) {
        const RigLight* L = &k_rigs[rig][k];
        if (!L->name) break;
        float az = TL_DEG2RAD(L->az), el = TL_DEG2RAD(L->el);
        vec3 dir = v3_add(v3_scale(v3_add(v3_scale(f, cosf(az)), v3_scale(side, sinf(az))), cosf(el)), v3(0, 0, sinf(el)));
        float d = L->dist * r;
        vec3 at = v3_add(c, v3_scale(dir, d));
        vec3 target = c;
        if (d < 0.0f) { // behind the subject, aimed further back (the background)
            at = v3_add(c, v3_scale(v3(dir.x, dir.y, 0.0f), -d));
            target = v3_add(c, v3_scale(v3(-f.x, -f.y, 0.0f), 5.0f * r));
            d = -d;
        }
        char name[TL_NAME_LEN];
        snprintf(name, sizeof name, "%s.%s", k_rig_objects[rig], L->name);
        int i = add_light(s, name, L->type, L->type == LIGHT_SUN ? v3_add(c, v3_scale(dir, 5.0f * r)) : at, &target);
        if (i < 0) break;
        Object* o = &s->objects[i];
        if (L->type == LIGHT_AREA) {
            o->light_shape = L->shape;
            o->light_size = L->sx * r;
            o->light_size_y = (L->sy > 0.0f ? L->sy : L->sx) * r;
            o->lx.spread = TL_DEG2RAD(L->spread);
        } else if (L->type == LIGHT_SPOT) {
            o->light_spot_size = TL_DEG2RAD(L->sx);
            o->light_spot_blend = 0.3f;
            o->light_radius = 0.05f * r;
        }
        float dist_eff = L->type == LIGHT_SUN ? 1.0f : v3_len(v3_sub(target, object_world_pos(o)));
        o->light_power_w = power_for(L->type, L->E, dist_eff);
        if (L->temp > 0.0f) {
            o->lx.use_temperature = true;
            o->lx.temperature = L->temp;
        }
        if (L->tint[0] + L->tint[1] + L->tint[2] > 0.0f) memcpy(o->light_color, L->tint, sizeof L->tint);
        o->lx.group = group_for(s, L->name);
        if (coll > 0) scene_coll_move_object(s, i, coll);
        if (out && n < cap) out[n] = i;
        n++;
    }
    s->lighting.revision++;
    return n;
}

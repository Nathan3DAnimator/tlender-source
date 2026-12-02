// S32: one-click VFX recipes (vfx_recipes.h), made of the program's own pieces: smoke_presets.c (fire, smoke,
// explosions; S9's Disturbance, S11's fire light), destruction.c (fracture, glue, debris chips), liquid.c and
// liquid_presets.c (the liquid, S16's whitewater on the GPU and foam shader), ocean.c (S15).
#include "vfx_recipes.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "destruction.h"
#include "fracture.h"
#include "i18n.h"
#include "liquid.h"
#include "liquid_presets.h"
#include "material_presets.h"
#include "mesh.h"
#include "ocean.h"
#include "render.h"
#include "rigidbody.h"
#include "scene.h"
#include "sim.h"
#include "smoke.h"
#include "smoke_presets.h"
#include "volume_object.h"

static const char* const NAMES[VFX_RECIPE_COUNT] = {
    N_("Explosão com destroços"), N_("Prédio desabando"), N_("O mar se abre"), N_("Coluna de fogo"), N_("Barco no oceano"),
};
static const char* const TIPS[VFX_RECIPE_COUNT] = {
    N_("Uma explosão no chão joga um bloco de concreto em pedaços, com lascas e a luz do fogo"),
    N_("Um prédio fraturado cuja cola cede ao próprio peso, com um anel de poeira na base (versão da F2: a completa vem com a fratura por material e os detritos automáticos)"),
    N_("Duas paredes invisíveis empurram a água de uma piscina para os lados e abrem um corredor seco, com spray e espuma"),
    N_("Uma coluna alta de fogo com a frente turbulenta e a luz do fogo"),
    N_("Um barco atravessa o oceano até o horizonte e deixa o rastro de Kelvin e a espuma"),
};
static const int FRAMES[VFX_RECIPE_COUNT] = { 96, 120, 72, 96, 240 };

const char* vfx_recipe_name(int r) { return r >= 0 && r < VFX_RECIPE_COUNT ? NAMES[r] : ""; }
const char* vfx_recipe_tip(int r) { return r >= 0 && r < VFX_RECIPE_COUNT ? TIPS[r] : ""; }
bool vfx_recipe_partial(int r) { return r == VFX_EXPLOSION_DEBRIS || r == VFX_BUILDING_COLLAPSE; }
int vfx_recipe_frames(int r) { return r >= 0 && r < VFX_RECIPE_COUNT ? FRAMES[r] : 0; }

// --- pieces -------------------------------------------------------------------------------------------------------------
static int box(Scene* s, const char* name, vec3 center, vec3 size) {
    int o = scene_add_primitive(s, PRIM_CUBE, center);
    if (o < 0) return -1;
    s->objects[o].scale = v3_scale(size, 0.5f); // the cube is 2 m
    scene_rename_object(s, o, name);
    return o;
}

// A thick passive box whose top is at `at` (thin pieces would tunnel through a plane)
static int ground(Scene* s, vec3 at, float size) {
    int o = box(s, TR("Chão"), v3(at.x, at.y, at.z - 0.25f), v3(size, size, 0.5f));
    if (o < 0) return -1;
    rigid_body_defaults(&s->objects[o].rigid, RB_PASSIVE);
    s->objects[o].rigid.shape = RB_SHAPE_BOX;
    s->objects[o].collision.use = true;
    return o;
}

// The scene's camera (the first one; a new one when there is none) at `from`, looking at `to`
static void frame_camera(Scene* s, vec3 from, vec3 to) {
    int cam = -1;
    for (int i = 0; i < s->object_count && cam < 0; i++)
        if (s->objects[i].type == OBJ_CAMERA) cam = i;
    vec3 d = v3_sub(to, from);
    float l = v3_len(d);
    d = l > 1e-6f ? v3_scale(d, 1.0f / l) : v3(0, 1, 0);
    // a camera looks along its -Z: rotate X by acos(-dz) (tilt up from looking down), then Z toward the direction
    vec3 rot = v3(acosf(fmaxf(-1.0f, fminf(1.0f, -d.z))), 0.0f, atan2f(-d.x, d.y));
    if (cam < 0) {
        cam = scene_add_camera(s, from, rot);
        if (cam < 0) return;
    }
    s->objects[cam].loc = from;
    s->objects[cam].rot = rot;
}

static void ensure_light(Scene* s) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_LIGHT) return;
    int l = scene_add_light_type(s, v3(0, 0, 20), LIGHT_SUN);
    if (l >= 0) s->objects[l].rot = v3(0.7f, 0.0f, 0.8f);
}

static void key_loc(Scene* s, int o, float frame, vec3 loc) {
    s->objects[o].loc = loc;
    anim_key_object(s, o, frame, KEY_LOC, 0, 0);
}

static void set_range(Scene* s, int recipe) {
    s->frame_start = 1;
    s->frame_end = FRAMES[recipe];
}

// A smoke preset by its id at `at` with extra settings over the preset's; the domain or -1
static int smoke(Scene* s, const char* id, vec3 at, const char* domain_params, const char* emitter_params) {
    int em = -1;
    int dom = smoke_preset_apply(s, smoke_preset_find(id), at, &em);
    if (dom < 0) return -1;
    VolumeData* v = object_volume(s, &s->objects[dom]);
    if (v && domain_params) smoke_domain_set_params(&v->smoke, domain_params);
    if (v) v->revision++;
    if (em >= 0 && emitter_params) smoke_object_set_params(&s->objects[em].smoke, emitter_params);
    return dom;
}

// --- the recipes ---------------------------------------------------------------------------------------------------------
static int g_blast = -1; // the destructible the explosion throws (vfx_recipe_build gives its pieces their speed)

// Every piece of the destructible flies out from its centre at 0.6..1.4 x speed and spins: the rigid bodies' start
// velocities (applied when their world is made, so after the simulations' reset)
static void blast_pieces(Scene* s, int index, float speed) {
    const Destructible* t = destruction_get(s, index);
    if (!t) return;
    vec3 c = v3(0, 0, 0);
    int n = 0;
    int* obj = malloc(sizeof(int) * (size_t)(t->piece_count ? t->piece_count : 1));
    if (!obj) return;
    for (int k = 0; k < t->piece_count; k++) {
        obj[k] = -1;
        for (int i = 0; i < s->object_count; i++)
            if (strcmp(s->objects[i].name, t->pieces[k].name) == 0) obj[k] = i;
        if (obj[k] >= 0) c = v3_add(c, object_world_pos(&s->objects[obj[k]])), n++;
    }
    if (n) c = v3_scale(c, 1.0f / (float)n);
    c.z -= 0.4f; // from below the middle: the pieces go up and out
    for (int k = 0; k < t->piece_count; k++) {
        if (obj[k] < 0) continue;
        vec3 d = v3_sub(object_world_pos(&s->objects[obj[k]]), c);
        float l = v3_len(d);
        uint32_t h = (uint32_t)k * 2654435761u ^ 0x5bd1e995u;
        h ^= h >> 15, h *= 0x2c1b3c6du, h ^= h >> 12;
        float r = (float)(h >> 8) * (1.0f / 16777216.0f);
        float f = speed * (0.6f + 0.8f * r);
        vec3 v = l > 1e-6f ? v3_scale(d, f / l) : v3(0, 0, f);
        rigid_body_set_initial_velocity(s, obj[k], v, v3((r - 0.5f) * 8.0f, (0.5f - r) * 6.0f, r * 4.0f));
    }
    free(obj);
}

static int explosion_debris(Scene* s, vec3 at, char* err, int cap) {
    ground(s, at, 40.0f);
    int block = box(s, TR("Bloco de concreto"), v3_add(at, v3(0, 0, 0.6f)), v3(1.6f, 1.2f, 1.2f));
    if (block < 0) return -1;
    FractureSettings fs;
    DestrGlue gl;
    fracture_settings_defaults(&fs);
    destr_glue_defaults(&gl);
    // as Object > Quick Effects > Explode: pieces of stone thrown outward at the start, chips at each break
    fracture_settings_pattern(&fs, FRAC_PAT_STONE);
    fs.count = 60;
    gl.strength = 2.0f; // weak: the blast breaks it (0 would be unbreakable)
    gl.activate_on_hit = false;
    gl.debris = true;
    // the pieces' outward speed is given by vfx_recipe_build after the reset (blast_pieces): Quick Explode's own
    // (explode_speed, set at the start frame by the destruction) did not reach the bodies (found here, see the note)
    int di = destruction_fracture(s, block, &fs, &gl, NULL, 0, 0, err, cap);
    if (di < 0) return -1;
    g_blast = di;
    // the fire: the ground explosion with S9's turbulent front and S11's fire light
    int dom = smoke(s, "artillery_explosion_1", at, "disturbance=10;disturbance_scale=0.2;shredding=20;fire_light=1", NULL);
    if (dom < 0) {
        snprintf(err, (size_t)cap, "%s", "sem memória para a explosão");
        return -1;
    }
    frame_camera(s, v3_add(at, v3(14.0f, -16.0f, 5.0f)), v3_add(at, v3(0, 0, 3.0f)));
    return dom;
}

static int building_collapse(Scene* s, vec3 at, char* err, int cap) {
    ground(s, at, 50.0f);
    int b = box(s, TR("Prédio"), v3_add(at, v3(0, 0, 5.0f)), v3(4.0f, 4.0f, 10.0f));
    if (b < 0) return -1;
    FractureSettings fs;
    DestrGlue gl;
    fracture_settings_defaults(&fs);
    destr_glue_defaults(&gl);
    fracture_settings_pattern(&fs, FRAC_PAT_STONE);
    fs.count = 140;
    // weak glue, nothing anchored: it gives way under the building's own weight and the floors come down
    gl.strength = 6.0f;
    gl.cluster_strength = 2.0f;
    gl.activate_on_hit = false;
    gl.anchor_height = 0.0f;
    gl.debris = true;
    if (destruction_fracture(s, b, &fs, &gl, NULL, 0, 0, err, cap) < 0) return -1;
    // the impact's dust: a ring along the ground as the floors land
    int dom = smoke(s, "smoke_shockwave", at, NULL, "frame_start=10;frame_end=40");
    if (dom < 0) {
        snprintf(err, (size_t)cap, "%s", "sem memória para a poeira");
        return -1;
    }
    Object* d = &s->objects[dom];
    d->scale = v3(2.5f, 2.5f, 2.0f); // a ring around the whole building
    frame_camera(s, v3_add(at, v3(22.0f, -26.0f, 9.0f)), v3_add(at, v3(0, 0, 4.0f)));
    return dom;
}

static int sea_parts(Scene* s, vec3 at, char* err, int cap) {
    ground(s, v3_add(at, v3(0, 0, -0.02f)), 30.0f);
    // the pool fills the domain's width: the walls push its middle aside, the sides have room to rise
    int d = box(s, TR("Domínio"), v3_add(at, v3(0, 0, 1.1f)), v3(8.0f, 8.0f, 2.2f));
    if (d < 0) return -1;
    int m = liquid_add(s, d, LIQ_DOMAIN);
    if (m < 0) {
        snprintf(err, (size_t)cap, "%s", "sem memória para o líquido");
        return -1;
    }
    LiquidSettings* ls = &s->mods.items[m].liquid;
    ls->resolution = 80;
    ls->frame_end = FRAMES[VFX_SEA_PARTS];
    ls->ww_spray = ls->ww_foam = ls->ww_bubbles = true;
    ls->ww_gpu = true; // S16 (on the CPU when the solver is)
    liquid_foam_shader(s, d);
    int w = box(s, TR("Água"), v3_add(at, v3(0, 0, 0.5f)), v3(8.0f, 8.0f, 1.0f));
    if (w >= 0) {
        int fm = liquid_add(s, w, LIQ_FLOW);
        if (fm >= 0) s->mods.items[fm].liquid.flow_behavior = LIQ_FLOW_GEOMETRY;
        s->objects[w].hide_render = true;
        s->objects[w].display_type = DISPLAY_WIRE;
    }
    // two invisible walls start together in the middle and slide apart, pushing the water to the sides
    for (int side = -1; side <= 1; side += 2) {
        int p = box(s, side < 0 ? TR("Parede esquerda") : TR("Parede direita"), v3_add(at, v3(0, 0.12f * (float)side, 1.3f)),
                    v3(8.4f, 0.16f, 2.6f));
        if (p < 0) continue;
        int em = liquid_add(s, p, LIQ_EFFECTOR);
        (void)em;
        key_loc(s, p, 1.0f, v3_add(at, v3(0, 0.12f * (float)side, 1.3f)));
        key_loc(s, p, 30.0f, v3_add(at, v3(0, 1.75f * (float)side, 1.3f)));
        s->objects[p].hide_render = true;
        s->objects[p].display_type = DISPLAY_WIRE;
    }
    frame_camera(s, v3_add(at, v3(-7.5f, -1.2f, 3.6f)), v3_add(at, v3(2.0f, 0, 0.5f)));
    return d;
}

static int fire_column(Scene* s, vec3 at, char* err, int cap) {
    ground(s, at, 30.0f);
    vec3 size = v3(3.0f, 3.0f, 9.0f);
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3_add(at, v3(0, 0, size.z * 0.5f - 0.1f)), size);
    if (dom < 0) {
        snprintf(err, (size_t)cap, "%s", "sem memória para o fogo");
        return -1;
    }
    VolumeData* v = object_volume(s, &s->objects[dom]);
    // a burning jet scaled up: fast fuel that burns all the way up, a little smoke, a turbulent front (S9), its light (S11)
    smoke_domain_set_params(&v->smoke, "voxel_size=0.06;burn_rate=5;heat_release=2.5;flame_gain=6;smoke_gain=0.6;expansion=0.5;"
                                       "temperature_cooling=0.9;flame_dissipation=3;smoke_dissipation=0.25;vorticity=0.8;noise_strength=0.8;"
                                       "noise_scale=0.4;fire_color=0;smoke_color=0.12,0.11,0.1;disturbance=8;disturbance_scale=0.25;"
                                       "shredding=15;fire_light=1;frame_end=96");
    v->revision++;
    int mat = smoke_material_new(s, SMOKE_KIND_FIRE, v->smoke.fire_color);
    if (mat >= 0) object_set_material(&s->objects[dom], mat);
    scene_rename_object(s, dom, TR("Coluna de fogo"));
    int e = scene_add_primitive(s, PRIM_CYLINDER, v3_add(at, v3(0, 0, 0.15f)));
    if (e >= 0) {
        Object* eo = &s->objects[e];
        eo->scale = v3(0.35f, 0.35f, 0.1f);
        smoke_object_defaults(&eo->smoke);
        eo->smoke.emit = true;
        eo->smoke.shape = SMOKE_SHAPE_CYLINDER;
        smoke_object_set_params(&eo->smoke, "density=0;fuel=5;temperature=1.4;velocity=0,0,9;velocity_influence=1;noise=0.6;noise_scale=0.15");
        eo->display_type = DISPLAY_WIRE;
        eo->hide_render = true;
        scene_rename_object(s, e, TR("Emissor do fogo"));
    }
    scene_select_only(s, dom);
    frame_camera(s, v3_add(at, v3(9.0f, -14.0f, 4.0f)), v3_add(at, v3(0, 0, 4.0f)));
    return dom;
}

static int boat_ocean(Scene* s, vec3 at, char* err, int cap) {
    int oc = ocean_boat_scene(s, at, false);
    if (oc < 0) {
        snprintf(err, (size_t)cap, "%s", "sem memória para o oceano");
        return -1;
    }
    frame_camera(s, v3_add(at, v3(-8.0f, -38.0f, 11.0f)), v3_add(at, v3(4.0f, 0, 0)));
    return oc;
}

int vfx_recipe_build(Scene* s, int recipe, vec3 at, char* err, int cap) {
    if (err && cap > 0) err[0] = 0;
    char dummy[8];
    if (!err) err = dummy, cap = (int)sizeof dummy;
    if (recipe < 0 || recipe >= VFX_RECIPE_COUNT) return -1;
    set_range(s, recipe);
    int o = -1;
    switch (recipe) {
    case VFX_EXPLOSION_DEBRIS: o = explosion_debris(s, at, err, cap); break;
    case VFX_BUILDING_COLLAPSE: o = building_collapse(s, at, err, cap); break;
    case VFX_SEA_PARTS: o = sea_parts(s, at, err, cap); break;
    case VFX_FIRE_COLUMN: o = fire_column(s, at, err, cap); break;
    case VFX_BOAT_OCEAN: o = boat_ocean(s, at, err, cap); break;
    default: break;
    }
    if (o < 0) return -1;
    ensure_light(s);
    scene_update_world(s);
    sim_reset_all(s); // the simulations start over with the new objects
    if (recipe == VFX_EXPLOSION_DEBRIS && g_blast >= 0) blast_pieces(s, g_blast, 9.0f);
    g_blast = -1;
    return o;
}

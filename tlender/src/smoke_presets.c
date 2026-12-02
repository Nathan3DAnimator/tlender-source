// Fire, smoke and explosion presets (smoke_presets.h). The numbers are the solver's (smoke.h: EmberGen's names, 24 fps,
// temperature 1 = 1000 K above the ambient, ignition at 0.6): small flames burn fast in small voxels with little
// turbulence, explosions are one or two frames of fuel with a strong expansion and a lot of vorticity, smoke effects
// have no fuel.
#include "smoke_presets.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "kernel/kernel_svm_types.h"
#include "nodes.h"
#include "scene.h"
#include "smoke.h"
#include "volume_object.h"

#define SPHERE SMOKE_SHAPE_SPHERE
#define BOX SMOKE_SHAPE_BOX
#define CYL SMOKE_SHAPE_CYLINDER
#define CONE SMOKE_SHAPE_CONE
#define TORUS SMOKE_SHAPE_TORUS

static const SmokePresetDef PRESETS[] = {
    // --- Fire
    { "candle_flame", N_("Vela"), N_("Uma chama pequena e calma, quase sem fumaça"), SMOKE_KIND_FIRE, { 0.24f, 0.24f, 0.5f }, 0.03f,
      SPHERE, { 0.006f, 0.006f, 0.012f },
      "voxel_size=0.003;burn_rate=9;heat_release=2.5;flame_gain=8;smoke_gain=0.05;expansion=0.1;temperature_cooling=2.5;"
      "flame_dissipation=10;smoke_dissipation=1;vorticity=0.08;noise_strength=0.02;noise_scale=0.03;fire_color=0;frame_end=250",
      "density=0;fuel=4;temperature=1.2;surface_thickness=0.003" },
    { "fire_torch", N_("Tocha"), N_("Fogo de tocha: chama alta e viva com um pouco de fumaça escura"), SMOKE_KIND_FIRE,
      { 0.7f, 0.7f, 1.6f }, 0.12f, CYL, { 0.05f, 0.05f, 0.04f },
      "voxel_size=0.008;burn_rate=6;heat_release=2;flame_gain=6;smoke_gain=0.6;expansion=0.4;temperature_cooling=1.6;"
      "flame_dissipation=7;smoke_dissipation=0.4;vorticity=0.4;noise_strength=0.32;noise_scale=0.08;fire_color=0;smoke_color=0.12,0.11,0.1",
      "density=0;fuel=3;temperature=1;noise=0.4;noise_scale=0.03;surface_thickness=0.01" },
    { "fire_jet_1", N_("Jato de fogo"), N_("Um jato de gás que queima em alta velocidade (maçarico, fogão industrial)"), SMOKE_KIND_FIRE,
      { 0.8f, 0.8f, 2.4f }, 0.08f, CYL, { 0.025f, 0.025f, 0.03f },
      "voxel_size=0.01;burn_rate=12;heat_release=2.5;flame_gain=8;smoke_gain=0.05;expansion=0.6;temperature_cooling=2;"
      "flame_dissipation=9;smoke_dissipation=1;vorticity=0.3;noise_strength=0.24;noise_scale=0.06;fire_color=1",
      "density=0;fuel=6;temperature=1.2;velocity=0,0,7;velocity_influence=1;surface_thickness=0.01" },
    { "stove_flame", N_("Chama de fogão"), N_("Um anel de chamas azuis de gás"), SMOKE_KIND_FIRE, { 0.5f, 0.5f, 0.4f }, 0.04f, TORUS,
      { 0.09f, 0.09f, 0.06f },
      "voxel_size=0.004;burn_rate=14;heat_release=2;flame_gain=8;smoke_gain=0;expansion=0.2;temperature_cooling=3;"
      "flame_dissipation=14;smoke_dissipation=2;vorticity=0.1;noise_strength=0.04;noise_scale=0.02;fire_color=3",
      "density=0;fuel=4;temperature=1.1;velocity_normal=0.4;surface_thickness=0.004" },
    { "campfire", N_("Fogueira"), N_("Fogueira de acampamento com fumaça cinza subindo"), SMOKE_KIND_FIRE, { 2.0f, 2.0f, 3.5f }, 0.12f,
      BOX, { 0.35f, 0.35f, 0.08f },
      "voxel_size=0.02;burn_rate=12;heat_release=2;flame_gain=4;smoke_gain=1.5;expansion=0.4;temperature_cooling=1.2;"
      "flame_dissipation=20;smoke_dissipation=0.15;vorticity=0.5;noise_strength=0.6;noise_scale=0.2;fire_color=0",
      "density=0;fuel=2.5;temperature=1;noise=0.7;noise_scale=0.08" },
    { "ground_fire_1", N_("Fogo no chão"), N_("Um tapete de fogo espalhado no chão"), SMOKE_KIND_FIRE, { 5.0f, 5.0f, 2.5f }, 0.05f, BOX,
      { 2.0f, 2.0f, 0.03f },
      "voxel_size=0.035;burn_rate=5;heat_release=1.8;flame_gain=6;smoke_gain=0.6;expansion=0.3;temperature_cooling=1.5;"
      "flame_dissipation=7;smoke_dissipation=0.3;vorticity=0.6;noise_strength=0.8;noise_scale=0.3;wind=0.6,0,0;fire_color=0",
      "density=0;fuel=2;temperature=1;noise=0.85;noise_scale=0.3;surface_thickness=0.05" },
    { "oil_fire", N_("Incêndio de óleo"), N_("Fogo grande e sujo com fumaça preta e densa"), SMOKE_KIND_FIRE, { 7.0f, 7.0f, 9.0f },
      0.2f, BOX, { 1.6f, 1.6f, 0.1f },
      "voxel_size=0.05;burn_rate=3;heat_release=2;flame_gain=5;smoke_gain=4;expansion=0.4;temperature_cooling=0.8;"
      "flame_dissipation=4;smoke_dissipation=0.02;vorticity=0.7;noise_strength=1;noise_scale=0.6;fire_color=2;"
      "smoke_color=0.04,0.04,0.04;display_density=1.5",
      "density=0;fuel=3;temperature=1;noise=0.6;noise_scale=0.4" },
    { "game_fire_loop_1", N_("Fogo de jogo"), N_("Fogo estilizado em loop, cores fortes e pouca fumaça"), SMOKE_KIND_FIRE,
      { 1.2f, 1.2f, 2.0f }, 0.1f, SPHERE, { 0.15f, 0.15f, 0.08f },
      "voxel_size=0.015;burn_rate=8;heat_release=2.5;flame_gain=9;smoke_gain=0.1;expansion=0.3;temperature_cooling=2;"
      "flame_dissipation=6;smoke_dissipation=1.5;vorticity=0.5;noise_strength=0.48;noise_scale=0.15;fire_color=1",
      "density=0;fuel=3;temperature=1.2;noise=0.5;noise_scale=0.1" },
    { "magic_projectile", N_("Fogo mágico"), N_("Chamas azuis de magia"), SMOKE_KIND_FIRE, { 1.0f, 1.0f, 1.8f }, 0.15f, SPHERE,
      { 0.1f, 0.1f, 0.1f },
      "voxel_size=0.012;burn_rate=8;heat_release=2;flame_gain=8;smoke_gain=0;expansion=0.2;temperature_cooling=2;"
      "flame_dissipation=5;smoke_dissipation=2;vorticity=0.8;noise_strength=0.6;noise_scale=0.1;fire_color=3",
      "density=0;fuel=3;temperature=1.1;noise=0.4" },
    // --- Explosions
    { "aerial_explosion_1", N_("Explosão aérea"), N_("Uma bola de fogo no ar que sobe e deixa fumaça escura"), SMOKE_KIND_EXPLOSION,
      { 8.0f, 8.0f, 10.0f }, 3.0f, SPHERE, { 0.6f, 0.6f, 0.6f },
      "voxel_size=0.06;burn_rate=4;heat_release=3;buoyancy_heat=0.35;flame_gain=2.5;smoke_gain=2.5;expansion=1.5;temperature_cooling=1.6;"
      "flame_dissipation=2.5;smoke_dissipation=0.03;vorticity=1.2;noise_strength=1.2;noise_scale=0.6;fire_color=2;"
      "smoke_color=0.1,0.09,0.08;frame_end=150",
      "mode=1;density=0;fuel=3;temperature=2;expansion=6;velocity_normal=8;frame_start=1;frame_end=3;noise=0.5;noise_scale=0.3" },
    { "artillery_explosion_1", N_("Explosão de artilharia"), N_("Explosão no chão que levanta fogo, poeira e fumaça"),
      SMOKE_KIND_EXPLOSION, { 10.0f, 10.0f, 9.0f }, 0.2f, SPHERE, { 0.8f, 0.8f, 0.5f },
      "voxel_size=0.07;burn_rate=4;heat_release=3;buoyancy_heat=0.35;flame_gain=2.5;smoke_gain=3;expansion=1.5;temperature_cooling=1.6;"
      "flame_dissipation=3;smoke_dissipation=0.02;vorticity=1;noise_strength=1.2;noise_scale=0.8;closed_walls=16;fire_color=2;"
      "smoke_color=0.22,0.18,0.14;frame_end=150",
      "mode=1;density=1;fuel=3;temperature=2;expansion=6;velocity=0,0,10;velocity_normal=6;frame_start=1;frame_end=3;noise=0.6" },
    { "game_explosion_1", N_("Explosão de jogo"), N_("Explosão rápida e brilhante, boa para efeitos de jogo"), SMOKE_KIND_EXPLOSION,
      { 5.0f, 5.0f, 5.0f }, 1.5f, SPHERE, { 0.4f, 0.4f, 0.4f },
      "voxel_size=0.04;burn_rate=7;heat_release=3;buoyancy_heat=0.35;flame_gain=2.5;smoke_gain=1;expansion=1.5;temperature_cooling=1.6;"
      "flame_dissipation=3;smoke_dissipation=0.5;vorticity=0.9;noise_strength=0.8;noise_scale=0.4;fire_color=1;frame_end=72",
      "mode=1;density=0;fuel=3;temperature=2;expansion=6;velocity_normal=6;frame_start=1;frame_end=2" },
    { "game_explosion_magic_1", N_("Explosão mágica"), N_("Explosão roxa de magia"), SMOKE_KIND_EXPLOSION, { 5.0f, 5.0f, 5.0f }, 1.5f,
      SPHERE, { 0.4f, 0.4f, 0.4f },
      "voxel_size=0.04;burn_rate=7;heat_release=3;buoyancy_heat=0.35;flame_gain=2.5;smoke_gain=0.4;expansion=1.5;temperature_cooling=1.6;"
      "flame_dissipation=2.5;smoke_dissipation=0.6;vorticity=1.2;noise_strength=1;noise_scale=0.35;fire_color=5;"
      "smoke_color=0.35,0.2,0.5;frame_end=72",
      "mode=1;density=0;fuel=3;temperature=2;expansion=6;velocity_normal=6;frame_start=1;frame_end=2" },
    { "gas_explosion_01", N_("Explosão de gás"), N_("Uma onda de fogo que se expande quase sem fumaça"), SMOKE_KIND_EXPLOSION,
      { 6.0f, 6.0f, 5.0f }, 1.0f, SPHERE, { 0.5f, 0.5f, 0.5f },
      "voxel_size=0.05;burn_rate=12;heat_release=3;buoyancy_heat=0.35;flame_gain=2.5;smoke_gain=0.2;expansion=1.5;temperature_cooling=1.6;"
      "flame_dissipation=4;smoke_dissipation=1;vorticity=0.8;noise_strength=0.8;noise_scale=0.4;fire_color=1;frame_end=60",
      "mode=1;density=0;fuel=3;temperature=2;expansion=6;velocity_normal=10;frame_start=1;frame_end=2" },
    { "muzzle_flash_1", N_("Disparo (muzzle flash)"), N_("O clarão de um tiro: um sopro curto de fogo para a frente"),
      SMOKE_KIND_EXPLOSION, { 1.2f, 0.5f, 0.5f }, 0.25f, CONE, { 0.02f, 0.02f, 0.03f },
      "voxel_size=0.005;burn_rate=30;heat_release=3;flame_gain=12;smoke_gain=0.4;expansion=4;temperature_cooling=4;"
      "flame_dissipation=25;smoke_dissipation=0.8;vorticity=0.6;noise_strength=0.4;noise_scale=0.05;buoyancy_heat=0.3;"
      "fire_color=1;frame_end=24",
      "mode=1;density=0.5;fuel=10;temperature=2;velocity=30,0,0;expansion=10;frame_start=1;frame_end=2" },
    // --- Smoke
    { "dry_ice_smoke", N_("Fumaça de gelo seco"), N_("Névoa fria e pesada que escorre e se espalha pelo chão"), SMOKE_KIND_SMOKE,
      { 3.0f, 3.0f, 1.2f }, 0.5f, SPHERE, { 0.12f, 0.12f, 0.08f },
      "voxel_size=0.02;buoyancy_heat=1;buoyancy_density=0.6;temperature_cooling=0.2;smoke_dissipation=0.08;vorticity=0.2;"
      "noise_strength=0.16;noise_scale=0.2;closed_walls=16;smoke_color=0.9,0.92,0.95",
      "density=2;temperature=-0.5;velocity=0,0,-0.3;noise=0.3" },
    { "chimney_smoke", N_("Chaminé"), N_("Fumaça de chaminé levada pelo vento"), SMOKE_KIND_SMOKE, { 6.0f, 3.0f, 5.0f }, 0.3f, CYL,
      { 0.2f, 0.2f, 0.05f },
      "voxel_size=0.04;buoyancy_heat=1;temperature_cooling=0.5;smoke_dissipation=0.05;vorticity=0.5;noise_strength=0.48;"
      "noise_scale=0.4;wind=1.8,0,0;smoke_color=0.45,0.45,0.47",
      "density=1.5;temperature=0.6;noise=0.3" },
    { "wispy_smoke_1", N_("Fumaça leve"), N_("Fios finos de fumaça subindo (incenso, vela apagada)"), SMOKE_KIND_SMOKE,
      { 0.6f, 0.6f, 1.5f }, 0.05f, SPHERE, { 0.008f, 0.008f, 0.008f },
      "voxel_size=0.005;buoyancy_heat=1;temperature_cooling=0.3;smoke_dissipation=0.1;vorticity=0.3;noise_strength=0.06;"
      "noise_scale=0.05;smoke_color=0.75,0.75,0.78",
      "density=4;temperature=0.8;surface_thickness=0.003" },
    { "steam_jet", N_("Jato de vapor"), N_("Vapor branco saindo sob pressão e sumindo depressa"), SMOKE_KIND_SMOKE,
      { 1.0f, 1.0f, 3.0f }, 0.1f, CYL, { 0.03f, 0.03f, 0.03f },
      "voxel_size=0.012;buoyancy_heat=1.5;temperature_cooling=1;smoke_dissipation=0.9;vorticity=0.4;noise_strength=0.4;"
      "noise_scale=0.08;smoke_color=0.95,0.95,0.97",
      "density=3;temperature=1;velocity=0,0,6;velocity_influence=1" },
    { "smoke_shockwave", N_("Poeira de impacto"), N_("Um anel de poeira que se espalha pelo chão com o impacto"), SMOKE_KIND_SMOKE,
      { 6.0f, 6.0f, 2.0f }, 0.15f, TORUS, { 0.6f, 0.6f, 0.4f },
      "voxel_size=0.035;buoyancy_heat=0.4;buoyancy_density=0.2;temperature_cooling=0.6;smoke_dissipation=0.06;vorticity=0.9;"
      "noise_strength=0.6;noise_scale=0.3;closed_walls=16;smoke_color=0.45,0.38,0.3;frame_end=120",
      "mode=1;density=2;temperature=0.3;velocity_normal=6;expansion=4;frame_start=1;frame_end=4;noise=0.6;noise_scale=0.3" },
    { "volcanic_eruption", N_("Erupção vulcânica"), N_("Coluna enorme de cinzas escuras subindo"), SMOKE_KIND_SMOKE,
      { 30.0f, 30.0f, 50.0f }, 1.0f, CYL, { 2.5f, 2.5f, 0.5f },
      "voxel_size=0.25;buoyancy_heat=1.5;temperature_cooling=0.15;smoke_dissipation=0.005;vorticity=1;noise_strength=2.4;"
      "noise_scale=4;smoke_color=0.12,0.11,0.1;display_density=1.5;frame_end=250",
      "density=3;temperature=2;velocity=0,0,15;velocity_influence=0.6;noise=0.5;noise_scale=1.5" },
    { "73_nebula", N_("Nebulosa"), N_("Nuvem colorida sem gravidade que se enrola devagar"), SMOKE_KIND_SMOKE, { 10.0f, 10.0f, 10.0f },
      5.0f, SPHERE, { 1.5f, 1.5f, 1.5f },
      "voxel_size=0.08;buoyancy_heat=0;gravity_scale=0;temperature_cooling=0;smoke_dissipation=0;vorticity=2;"
      "noise_strength=1.6;noise_scale=1.5;noise_speed=0.3;noise_mask=0;closed_walls=63;smoke_color=0.55,0.35,0.85;frame_end=250",
      "mode=1;density=1.5;temperature=0;noise=0.9;noise_scale=0.8;frame_start=1;frame_end=10" },
};
#define PRESET_COUNT ((int)(sizeof PRESETS / sizeof *PRESETS))

int smoke_preset_count(void) { return PRESET_COUNT; }
const SmokePresetDef* smoke_preset_at(int i) { return i >= 0 && i < PRESET_COUNT ? &PRESETS[i] : NULL; }
int smoke_preset_find(const char* id) {
    for (int i = 0; i < PRESET_COUNT; i++)
        if (strcmp(PRESETS[i].id, id) == 0) return i;
    return -1;
}

int smoke_material_new(Scene* s, int kind, int fire_color) {
    static const char* names[3] = { "Smoke", "Fire", "Explosion" };
    static const int nodes[3] = { NODE_VOLUME_SMOKE, NODE_VOLUME_FIRE, NODE_VOLUME_EXPLOSION };
    if (kind < 0 || kind > 2) kind = SMOKE_KIND_SMOKE;
    int m = scene_add_material(s, names[kind]);
    if (m < 0) return -1;
    NodeTree* t = s->materials[m].tree;
    nodetree_init(t);
    int out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 300, 0), n = nodetree_add_node(t, nodes[kind], 0, 0);
    if (out < 0 || n < 0) return m;
    t->nodes[n].prop[0] = fire_color;
    nodetree_link(t, n, 0, out, 1);
    t->active = n;
    return m;
}

int smoke_magic_trail(Scene* s, const int* objects, int count) {
    // the path: the objects' bounds at every frame of the scene's range (every 2nd frame past 250 of them)
    vec3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
    float size = 0.0f;
    int used = 0;
    int f0 = s->frame_start, f1 = s->frame_end > s->frame_start ? s->frame_end : s->frame_start;
    int step = (f1 - f0) > 250 ? 2 : 1;
    for (int f = f0; f <= f1; f += step) {
        anim_evaluate_scene(s, (float)f);
        scene_update_world(s);
        for (int i = 0; i < count; i++) {
            int k = objects[i];
            if (k < 0 || k >= s->object_count) continue;
            const Object* o = &s->objects[k];
            if (o->type != OBJ_MESH && o->type != OBJ_CURVE) continue;
            vec3 a, b;
            object_world_bounds(s, o, &a, &b);
            if (!used) lo = a, hi = b;
            else lo = v3_min(lo, a), hi = v3_max(hi, b);
            vec3 e = v3_sub(b, a);
            size = fmaxf(size, fmaxf(e.x, fmaxf(e.y, e.z)));
            used++;
        }
    }
    anim_evaluate_scene(s, (float)s->frame_current); // the scene back at its frame
    scene_update_world(s);
    if (!used) return -1;
    for (int i = 0; i < count; i++) {
        int k = objects[i];
        if (k < 0 || k >= s->object_count) continue;
        Object* o = &s->objects[k];
        if (o->type != OBJ_MESH && o->type != OBJ_CURVE) continue;
        smoke_object_defaults(&o->smoke);
        o->smoke.emit = true;
        o->smoke.shape = o->type == OBJ_CURVE ? SMOKE_SHAPE_CURVE : SMOKE_SHAPE_MESH;
        // a little fuel that burns at once and a faint smoke; the gas barely takes the object's speed: it stays behind
        smoke_object_set_params(&o->smoke, "density=0.15;fuel=1.5;temperature=0.9;velocity_factor=0.15;noise=0.5;noise_scale=0.1");
    }
    // the domain: the path, a margin of the objects' size around it (and room above for the little it rises)
    float m = fmaxf(size, 0.2f);
    vec3 dlo = v3(lo.x - m, lo.y - m, lo.z - m), dhi = v3(hi.x + m, hi.y + m, hi.z + 2.0f * m);
    vec3 dsize = v3_sub(dhi, dlo), dc = v3_scale(v3_add(dlo, dhi), 0.5f);
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, dc, dsize);
    if (dom < 0) return -1;
    VolumeData* v = object_volume(s, &s->objects[dom]);
    // a cool fire that fades in about a second, swirls a little and hardly rises; purple (the magic colors)
    smoke_domain_set_params(&v->smoke, "burn_rate=14;heat_release=0.6;flame_gain=7;smoke_gain=0.25;expansion=0.05;buoyancy_heat=0.12;"
                                       "temperature_cooling=3;flame_dissipation=4;smoke_dissipation=3;vorticity=0.7;"
                                       "noise_strength=0.5;noise_scale=0.18;noise_mask=1;fire_color=5;smoke_color=0.35,0.25,0.6");
    v->smoke.voxel_size = fmaxf(fmaxf(dsize.x, dsize.y), dsize.z) / 160.0f;
    if (v->smoke.voxel_size < m / 12.0f) v->smoke.voxel_size = m / 12.0f; // (a long path: no finer than the object needs)
    v->smoke.frame_start = f0;
    v->smoke.frame_end = f1;
    v->revision++;
    int mt = smoke_material_new(s, SMOKE_KIND_FIRE, v->smoke.fire_color);
    if (mt >= 0) object_set_material(&s->objects[dom], mt);
    scene_rename_object(s, dom, TR("Rastro mágico"));
    scene_select_only(s, dom);
    return dom;
}

static PrimitiveType shape_primitive(int shape) {
    switch (shape) {
    case SMOKE_SHAPE_BOX: return PRIM_CUBE;
    case SMOKE_SHAPE_CYLINDER: return PRIM_CYLINDER;
    case SMOKE_SHAPE_CONE: return PRIM_CONE;
    case SMOKE_SHAPE_TORUS: return PRIM_TORUS;
    default: return PRIM_UV_SPHERE;
    }
}

int smoke_preset_apply(Scene* s, int preset, vec3 at, int* emitter) {
    const SmokePresetDef* p = smoke_preset_at(preset);
    if (emitter) *emitter = -1;
    if (!p) return -1;
    float margin = p->emitter_height;
    vec3 center = v3(at.x, at.y, at.z - margin + p->domain.z * 0.5f);
    // explosions in the air and nebulas sit in the middle: their emitter height is from the bottom anyway
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, center, p->domain);
    if (dom < 0) return -1;
    VolumeData* v = object_volume(s, &s->objects[dom]);
    smoke_domain_set_params(&v->smoke, p->domain_params);
    v->revision++;
    int m = smoke_material_new(s, p->kind, v->smoke.fire_color);
    if (m >= 0) object_set_material(&s->objects[dom], m);
    char name[64];
    snprintf(name, sizeof name, "%s", TR(p->name));
    scene_rename_object(s, dom, name);
    // the emitter: a primitive mesh (the look), its exact shape for the solver
    int e = scene_add_primitive(s, shape_primitive(p->shape), at);
    if (e >= 0) {
        Object* eo = &s->objects[e];
        eo->scale = p->emitter_scale;
        if (p->shape == SMOKE_SHAPE_CONE && p->domain.x > 2.0f * p->domain.z) eo->rot = v3(0, 1.5707963f, 0); // a horizontal effect (muzzle flash): along +X
        smoke_object_defaults(&eo->smoke);
        eo->smoke.emit = true;
        eo->smoke.shape = (uint8_t)p->shape;
        smoke_object_set_params(&eo->smoke, p->emitter_params);
        eo->display_type = DISPLAY_WIRE;
        eo->hide_render = true;
        snprintf(name, sizeof name, "%s %s", TR(p->name), TR("Emissor"));
        scene_rename_object(s, e, name);
    }
    if (emitter) *emitter = e;
    scene_select_only(s, dom);
    return dom;
}

int smoke_quick_effect(Scene* s, int kind, const int* objects, int count) {
    vec3 lo = v3(0, 0, 0), hi = v3(0, 0, 0);
    int used = 0;
    for (int i = 0; i < count; i++) {
        int k = objects[i];
        if (k < 0 || k >= s->object_count) continue;
        Object* o = &s->objects[k];
        if (o->type != OBJ_MESH && o->type != OBJ_CURVE) continue;
        vec3 a, b;
        object_world_bounds(s, o, &a, &b);
        if (!used) lo = a, hi = b;
        else lo = v3_min(lo, a), hi = v3_max(hi, b);
        smoke_object_defaults(&o->smoke);
        o->smoke.emit = true;
        o->smoke.shape = o->type == OBJ_CURVE ? SMOKE_SHAPE_CURVE : SMOKE_SHAPE_MESH;
        if (kind == SMOKE_KIND_FIRE) o->smoke.density = 0.0f, o->smoke.fuel = 2.0f;
        if (kind == SMOKE_KIND_EXPLOSION) {
            o->smoke.mode = SMOKE_EMIT_MAX;
            o->smoke.density = 0.5f;
            o->smoke.fuel = 10.0f;
            o->smoke.temperature = 2.0f;
            o->smoke.expansion = 18.0f;
            o->smoke.velocity_normal = 6.0f;
            o->smoke.frame_start = s->frame_start;
            o->smoke.frame_end = s->frame_start + 1;
        }
        used++;
    }
    if (!used) return -1;
    // Blender's Quick Smoke: the bounds, grown (the domain twice as wide, and tall for the plume to rise)
    vec3 size = v3_sub(hi, lo);
    float r = fmaxf(fmaxf(size.x, size.y), fmaxf(size.z, 0.2f));
    vec3 c = v3_scale(v3_add(lo, hi), 0.5f);
    vec3 dsize = kind == SMOKE_KIND_EXPLOSION ? v3(r * 6.0f, r * 6.0f, r * 6.0f)
                                               : v3(fmaxf(size.x, r) * 2.5f, fmaxf(size.y, r) * 2.5f, r * 5.0f);
    vec3 dc = kind == SMOKE_KIND_EXPLOSION ? v3(c.x, c.y, c.z + r) : v3(c.x, c.y, lo.z - r * 0.25f + dsize.z * 0.5f);
    int dom = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, dc, dsize);
    if (dom < 0) return -1;
    VolumeData* v = object_volume(s, &s->objects[dom]);
    v->smoke.voxel_size = fmaxf(fmaxf(dsize.x, dsize.y), dsize.z) / 128.0f;
    if (kind == SMOKE_KIND_FIRE) smoke_domain_set_params(&v->smoke, "smoke_gain=0.8;fire_color=0");
    if (kind == SMOKE_KIND_EXPLOSION)
        smoke_domain_set_params(&v->smoke, "burn_rate=5;heat_release=3;flame_gain=7;smoke_gain=2;expansion=6;vorticity=1.1;"
                                           "noise_strength=1;flame_dissipation=3;smoke_dissipation=0.04;fire_color=2;"
                                           "smoke_color=0.12,0.11,0.1");
    v->revision++;
    int m = smoke_material_new(s, kind, v->smoke.fire_color);
    if (m >= 0) object_set_material(&s->objects[dom], m);
    scene_select_only(s, dom);
    return dom;
}

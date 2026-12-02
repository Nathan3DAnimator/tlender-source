// Ready-made liquid setups (Add > Simulation > Liquids), after LiquiGen's preset list (dam break, droplet, ball drop
// splash, waterfall, fountain, honey, lava, mercury, toothpaste, goo, caustics pool, boat wake, crossing streams, wall
// splat, cube fill, wave maker), and Blender's Quick Liquid. Each makes the objects of its scene with Tlender's own
// sizes and settings (nothing of LiquiGen's files is used): a domain with the liquid's material, the flows (shown as
// wire, out of the render, as Blender's Quick Liquid does) and the effectors (animated where the effect needs it).
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "liquid.h"
#include "liquid_presets.h"
#include "material_presets.h"
#include "modifier.h"
#include "rigidbody.h"
#include "scene.h"

static const char* const NAMES[LQP_COUNT] = {
    N_("Represa rompendo"), N_("Gota"), N_("Respingo de bola"), N_("Cachoeira"), N_("Fonte"), N_("Mel"), N_("Lava"),
    N_("Mercúrio"), N_("Pasta de dente"), N_("Gosma"), N_("Piscina com cáusticas"), N_("Rastro de barco"),
    N_("Jatos cruzados"), N_("Splat na parede"), N_("Encher o cubo"), N_("Ondas"), N_("Objetos flutuando"),
};
static const char* const TIPS[LQP_COUNT] = {
    N_("Uma coluna de água desaba e corre pelo tanque até a outra parede"),
    N_("Uma gota cai numa poça (tensão superficial)"),
    N_("Uma bola animada cai numa piscina e espirra água"),
    N_("Água entra por cima, desce por uma saliência e sai por um dreno"),
    N_("Um jato vertical sai do fundo de uma poça"),
    N_("Um fio de mel muito viscoso cai e se enrola no chão"),
    N_("Lava viscosa e incandescente desce por uma rampa"),
    N_("Uma bola de metal líquido cai e se espalha (tensão superficial alta)"),
    N_("Um fio grosso de pasta sai de um bico que anda e fica de pé"),
    N_("Uma bola de gosma verde cai sobre um jato de gosma"),
    N_("Uma piscina com um batedor de ondas e um sol para as cáusticas"),
    N_("Um barco atravessa a piscina e deixa um rastro"),
    N_("Dois jatos se cruzam no meio do domínio"),
    N_("Uma bola de água é lançada contra a parede"),
    N_("Um jato enche o domínio aos poucos"),
    N_("Um batedor numa ponta do tanque faz ondas"),
    N_("Corpos rígidos caem numa piscina: os leves flutuam e balançam, o pesado afunda"),
};

const char* liquid_preset_name(int p) { return p >= 0 && p < LQP_COUNT ? NAMES[p] : ""; }
const char* liquid_preset_tip(int p) { return p >= 0 && p < LQP_COUNT ? TIPS[p] : ""; }

// --- materials ----------------------------------------------------------------------------------------------------------
typedef enum LiqMat { LM_WATER, LM_HONEY, LM_LAVA, LM_MERCURY, LM_TOOTHPASTE, LM_GOO } LiqMat;

static int find_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

// Principled inputs (nodes.c's order): 0 base color, 1 metallic, 2 roughness, 3 IOR, 7 subsurface weight, 17
// transmission, 26 emission color, 27 emission strength
static void principled(Scene* s, int m, const float base[3], float metallic, float rough, float ior, float sss, float trans,
                       const float emit[3], float emit_strength) {
    NodeTree* t = s->materials[m].tree;
    int p = nodetree_surface_principled(t);
    if (p < 0) return;
    Node* n = &t->nodes[p];
    memcpy(n->in[0], base, sizeof(float) * 3);
    n->in[1][0] = metallic, n->in[2][0] = rough, n->in[3][0] = ior, n->in[7][0] = sss, n->in[17][0] = trans;
    if (emit) memcpy(n->in[26], emit, sizeof(float) * 3);
    n->in[27][0] = emit_strength;
}

static int liquid_material(Scene* s, int kind) {
    static const char* const names[] = { NULL, N_("Mel"), N_("Lava"), N_("Mercúrio"), N_("Pasta de dente"), N_("Gosma") };
    if (kind == LM_WATER) {
        int m = find_material(s, TR(material_preset_name(MATPRESET_WATER)));
        return m >= 0 ? m : scene_add_material_preset(s, MATPRESET_WATER);
    }
    const char* name = TR(names[kind]);
    int m = find_material(s, name);
    if (m >= 0) return m;
    m = scene_add_material(s, name);
    if (m < 0) return -1;
    switch (kind) {
    case LM_HONEY: principled(s, m, (float[3]){ 0.95f, 0.5f, 0.06f }, 0.0f, 0.08f, 1.5f, 0.2f, 0.7f, NULL, 0.0f); break;
    case LM_LAVA:
        principled(s, m, (float[3]){ 0.05f, 0.02f, 0.015f }, 0.0f, 0.7f, 1.5f, 0.0f, 0.0f, (float[3]){ 1.0f, 0.28f, 0.04f }, 6.0f);
        break;
    case LM_MERCURY: principled(s, m, (float[3]){ 0.85f, 0.86f, 0.88f }, 1.0f, 0.04f, 1.5f, 0.0f, 0.0f, NULL, 0.0f); break;
    case LM_TOOTHPASTE: principled(s, m, (float[3]){ 0.95f, 0.96f, 0.98f }, 0.0f, 0.3f, 1.45f, 0.4f, 0.0f, NULL, 0.0f); break;
    case LM_GOO:
        principled(s, m, (float[3]){ 0.25f, 0.85f, 0.12f }, 0.0f, 0.12f, 1.4f, 0.3f, 0.45f, (float[3]){ 0.3f, 1.0f, 0.2f }, 0.3f);
        break;
    }
    return m;
}

int liquid_foam_shader(Scene* s, int domain_object) {
    LiquidSettings* ls = liquid_settings_of(s, domain_object);
    if (!ls || ls->role != LIQ_DOMAIN) return -1;
    int water = find_material(s, TR(material_preset_name(MATPRESET_WATER_FOAM)));
    if (water < 0) water = scene_add_material_preset(s, MATPRESET_WATER_FOAM);
    int foam = find_material(s, TR(material_preset_name(MATPRESET_FOAM)));
    if (foam < 0) foam = scene_add_material_preset(s, MATPRESET_FOAM);
    if (water < 0 || foam < 0) return -1;
    Object* o = &s->objects[domain_object];
    if (o->slot_count == 0 && !object_add_slot(o)) return -1;
    o->mat_slots[0] = water;
    int slot = ls->ww_material_slot > 0 && ls->ww_material_slot < o->slot_count ? ls->ww_material_slot : -1;
    if (slot < 0) {
        if (!object_add_slot(o)) return -1;
        slot = o->slot_count - 1;
    }
    o->mat_slots[slot] = foam;
    o->active_slot = 0;
    ls->ww_material_slot = slot;
    return foam;
}

// --- objects ------------------------------------------------------------------------------------------------------------
static int box(Scene* s, const char* name, vec3 center, vec3 size) {
    int o = scene_add_primitive(s, PRIM_CUBE, center);
    if (o < 0) return -1;
    s->objects[o].scale = v3_scale(size, 0.5f); // the cube is 2 m
    scene_rename_object(s, o, TR(name));
    return o;
}

static int ball(Scene* s, const char* name, vec3 center, float r) {
    int o = scene_add_uv_sphere(s, 32, 16, r, center);
    if (o < 0) return -1;
    scene_rename_object(s, o, TR(name));
    return o;
}

static int cylinder(Scene* s, const char* name, vec3 center, float r, float depth) {
    int o = scene_add_primitive(s, PRIM_CYLINDER, center);
    if (o < 0) return -1;
    s->objects[o].scale = v3(r, r, depth * 0.5f);
    scene_rename_object(s, o, TR(name));
    return o;
}

// A flow: shown as wire, out of the render (Blender's Quick Liquid)
static LiquidSettings* flow(Scene* s, int o, int behavior) {
    int m = liquid_add(s, o, LIQ_FLOW);
    if (m < 0) return NULL;
    LiquidSettings* ls = &s->mods.items[m].liquid;
    ls->flow_behavior = (uint8_t)behavior;
    s->objects[o].display_type = DISPLAY_WIRE;
    s->objects[o].hide_render = true;
    return ls;
}

static LiquidSettings* effector(Scene* s, int o) {
    int m = liquid_add(s, o, LIQ_EFFECTOR);
    return m >= 0 ? &s->mods.items[m].liquid : NULL;
}

// A rigid body that floats in the liquid (an effector with buoyancy): active, its mass from a density (kg/m^3)
static void floater(Scene* s, int o, bool sphere, float density, float volume) {
    if (o < 0) return;
    rigid_body_defaults(&s->objects[o].rigid, RB_ACTIVE);
    s->objects[o].rigid.shape = sphere ? RB_SHAPE_SPHERE : RB_SHAPE_BOX;
    s->objects[o].rigid.mass = density * volume;
    LiquidSettings* ls = effector(s, o);
    if (ls) ls->effector_buoyancy = true;
}

static LiquidSettings* domain(Scene* s, int o, int res, int mat) {
    int m = liquid_add(s, o, LIQ_DOMAIN);
    if (m < 0) return NULL;
    LiquidSettings* ls = &s->mods.items[m].liquid;
    ls->resolution = res;
    if (mat >= 0) object_set_material(&s->objects[o], mat);
    return ls;
}

static void key_loc(Scene* s, int o, float frame, vec3 loc) {
    s->objects[o].loc = loc;
    anim_key_object(s, o, frame, KEY_LOC, 0, 0);
}

// A paddle swinging along x between a and b every `period` frames, over the scene's range
static void key_swing(Scene* s, int o, vec3 a, vec3 b, int period) {
    for (int f = s->frame_start, k = 0; f <= s->frame_end + period; f += period / 2, k++) key_loc(s, o, (float)f, (k & 1) ? b : a);
    s->objects[o].loc = a;
}

int liquid_preset_build(Scene* s, int preset, vec3 at) {
    if (preset < 0 || preset >= LQP_COUNT) return -1;
    scene_deselect_all(s);
    int d = -1;
    LiquidSettings* ls;
    switch (preset) {
    case LQP_DAM_BREAK:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(4, 2, 2));
        domain(s, d, 96, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Coluna de água"), v3_add(at, v3(-1.5f, 0, 0.6f)), v3(1, 2, 1.2f)), LIQ_FLOW_GEOMETRY);
        break;
    case LQP_DROPLET:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(2, 2, 2));
        ls = domain(s, d, 80, liquid_material(s, LM_WATER));
        if (ls) ls->surface_tension = 0.072f;
        flow(s, box(s, N_("Poça"), v3_add(at, v3(0, 0, 0.25f)), v3(2, 2, 0.5f)), LIQ_FLOW_GEOMETRY);
        flow(s, ball(s, N_("Gota"), v3_add(at, v3(0, 0, 1.45f)), 0.22f), LIQ_FLOW_GEOMETRY);
        break;
    case LQP_BALL_SPLASH: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(3, 3, 2));
        domain(s, d, 80, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Piscina"), v3_add(at, v3(0, 0, 0.4f)), v3(3, 3, 0.8f)), LIQ_FLOW_GEOMETRY);
        int b = ball(s, N_("Bola"), v3_add(at, v3(0, 0, 2.6f)), 0.35f);
        effector(s, b);
        key_loc(s, b, (float)s->frame_start, v3_add(at, v3(0, 0, 2.6f)));
        key_loc(s, b, (float)s->frame_start + 18.0f, v3_add(at, v3(0, 0, 0.45f)));
        break;
    }
    case LQP_WATERFALL: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1.5f)), v3(3, 1.5f, 3));
        domain(s, d, 80, liquid_material(s, LM_WATER));
        ls = flow(s, box(s, N_("Entrada"), v3_add(at, v3(-1.3f, 0, 2.6f)), v3(0.3f, 1.2f, 0.3f)), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[0] = 1.5f;
        effector(s, box(s, N_("Saliência"), v3_add(at, v3(-0.9f, 0, 1.9f)), v3(1.2f, 1.5f, 0.2f)));
        flow(s, box(s, N_("Dreno"), v3_add(at, v3(1.3f, 0, 0.15f)), v3(0.4f, 1.5f, 0.3f)), LIQ_FLOW_OUTFLOW);
        break;
    }
    case LQP_FOUNTAIN:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1.5f)), v3(2, 2, 3));
        domain(s, d, 80, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Poça"), v3_add(at, v3(0, 0, 0.2f)), v3(2, 2, 0.4f)), LIQ_FLOW_GEOMETRY);
        ls = flow(s, cylinder(s, N_("Bico"), v3_add(at, v3(0, 0, 0.55f)), 0.08f, 0.1f), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[2] = 6.0f;
        flow(s, box(s, N_("Dreno"), v3_add(at, v3(0.85f, 0.85f, 0.1f)), v3(0.3f, 0.3f, 0.2f)), LIQ_FLOW_OUTFLOW);
        break;
    case LQP_HONEY:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(2, 2, 2));
        ls = domain(s, d, 80, liquid_material(s, LM_HONEY));
        if (ls) ls->use_viscosity = true, ls->viscosity = 0.05f, ls->flip_ratio = 0.5f;
        ls = flow(s, ball(s, N_("Bico de mel"), v3_add(at, v3(0, 0, 1.85f)), 0.06f), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[2] = -1.0f, ls->flow_viscosity = 0.05f;
        break;
    case LQP_LAVA: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(4, 2, 2));
        ls = domain(s, d, 80, liquid_material(s, LM_LAVA));
        if (ls) ls->use_viscosity = true, ls->viscosity = 0.3f, ls->flip_ratio = 0.3f;
        ls = flow(s, box(s, N_("Cratera"), v3_add(at, v3(-1.6f, 0, 1.6f)), v3(0.4f, 0.6f, 0.3f)), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[0] = 0.8f, ls->flow_viscosity = 0.3f;
        int r = box(s, N_("Rampa"), v3_add(at, v3(0, 0, 0.7f)), v3(4.4f, 2.4f, 0.2f));
        s->objects[r].rot.y = 0.3f;
        effector(s, r);
        break;
    }
    case LQP_MERCURY:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(2, 2, 2));
        ls = domain(s, d, 80, liquid_material(s, LM_MERCURY));
        if (ls) ls->surface_tension = 0.2f, ls->flip_ratio = 0.9f;
        flow(s, ball(s, N_("Mercúrio"), v3_add(at, v3(0, 0, 1.3f)), 0.35f), LIQ_FLOW_GEOMETRY);
        break;
    case LQP_TOOTHPASTE: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 0.75f)), v3(2, 2, 1.5f));
        ls = domain(s, d, 96, liquid_material(s, LM_TOOTHPASTE));
        if (ls) ls->use_viscosity = true, ls->viscosity = 5.0f, ls->flip_ratio = 0.1f, ls->viscosity_iterations = 60;
        int n = ball(s, N_("Bico"), v3_add(at, v3(-0.6f, -0.3f, 0.9f)), 0.07f);
        ls = flow(s, n, LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[2] = -0.8f, ls->flow_viscosity = 5.0f, ls->source_factor = 0.0f;
        key_loc(s, n, (float)s->frame_start, v3_add(at, v3(-0.6f, -0.3f, 0.9f)));
        key_loc(s, n, (float)s->frame_start + 60.0f, v3_add(at, v3(0.6f, 0.3f, 0.9f)));
        break;
    }
    case LQP_GOO:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(2, 2, 2));
        ls = domain(s, d, 80, liquid_material(s, LM_GOO));
        if (ls) ls->use_viscosity = true, ls->viscosity = 0.15f, ls->flip_ratio = 0.5f, ls->surface_tension = 0.05f;
        flow(s, ball(s, N_("Gosma"), v3_add(at, v3(0, 0, 1.4f)), 0.3f), LIQ_FLOW_GEOMETRY);
        ls = flow(s, ball(s, N_("Jato de gosma"), v3_add(at, v3(0.7f, 0, 0.5f)), 0.08f), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[0] = -1.5f, ls->initial_velocity[2] = 1.0f;
        break;
    case LQP_POOL: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 0.75f)), v3(4, 4, 1.5f));
        domain(s, d, 80, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Piscina"), v3_add(at, v3(0, 0, 0.3f)), v3(4, 4, 0.6f)), LIQ_FLOW_GEOMETRY);
        int p = box(s, N_("Batedor"), v3_add(at, v3(-1.8f, 0, 0.6f)), v3(0.15f, 3.8f, 1.0f));
        effector(s, p);
        key_swing(s, p, v3_add(at, v3(-1.85f, 0, 0.6f)), v3_add(at, v3(-1.55f, 0, 0.6f)), 24);
        int sun = scene_add_light_type(s, v3_add(at, v3(1, -1, 4)), LIGHT_SUN);
        if (sun >= 0) s->objects[sun].rot = v3(0.35f, 0.2f, 0.0f), s->objects[sun].light_power_w = 4.0f;
        break;
    }
    case LQP_BOAT_WAKE: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 0.75f)), v3(6, 3, 1.5f));
        domain(s, d, 96, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Piscina"), v3_add(at, v3(0, 0, 0.25f)), v3(6, 3, 0.5f)), LIQ_FLOW_GEOMETRY);
        int b = box(s, N_("Barco"), v3_add(at, v3(-2.6f, 0, 0.5f)), v3(0.8f, 0.3f, 0.3f));
        effector(s, b);
        key_loc(s, b, (float)s->frame_start, v3_add(at, v3(-2.6f, 0, 0.5f)));
        key_loc(s, b, (float)s->frame_start + 96.0f, v3_add(at, v3(2.6f, 0, 0.5f)));
        break;
    }
    case LQP_CROSSING:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(3, 2, 2));
        domain(s, d, 80, liquid_material(s, LM_WATER));
        ls = flow(s, ball(s, N_("Jato A"), v3_add(at, v3(-1.3f, 0, 0.6f)), 0.1f), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[0] = 3.5f, ls->initial_velocity[2] = 2.5f;
        ls = flow(s, ball(s, N_("Jato B"), v3_add(at, v3(1.3f, 0.1f, 0.6f)), 0.1f), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[0] = -3.5f, ls->initial_velocity[2] = 2.5f;
        flow(s, box(s, N_("Dreno"), v3_add(at, v3(0, 0, 0.1f)), v3(3, 2, 0.2f)), LIQ_FLOW_OUTFLOW);
        break;
    case LQP_WALL_SPLAT:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(3, 2, 2));
        ls = domain(s, d, 80, liquid_material(s, LM_WATER));
        if (ls) ls->surface_tension = 0.072f;
        ls = flow(s, ball(s, N_("Bola de água"), v3_add(at, v3(-0.9f, 0, 1.0f)), 0.3f), LIQ_FLOW_GEOMETRY);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[0] = 6.0f, ls->initial_velocity[2] = 1.0f;
        break;
    case LQP_CUBE_FILL:
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(2, 2, 2));
        domain(s, d, 64, liquid_material(s, LM_WATER));
        ls = flow(s, ball(s, N_("Torneira"), v3_add(at, v3(0, 0, 1.8f)), 0.12f), LIQ_FLOW_INFLOW);
        if (ls) ls->use_initial_velocity = true, ls->initial_velocity[2] = -2.0f;
        break;
    case LQP_FLOATING: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 1)), v3(4, 4, 2));
        domain(s, d, 80, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Piscina"), v3_add(at, v3(0, 0, 0.4f)), v3(4, 4, 0.8f)), LIQ_FLOW_GEOMETRY);
        int g = box(s, N_("Chão"), v3_add(at, v3(0, 0, -0.25f)), v3(6, 6, 0.5f));
        if (g >= 0) rigid_body_defaults(&s->objects[g].rigid, RB_PASSIVE), s->objects[g].rigid.shape = RB_SHAPE_BOX;
        floater(s, box(s, N_("Caixa leve"), v3_add(at, v3(-1.0f, 0, 1.4f)), v3(0.5f, 0.5f, 0.5f)), false, 400.0f, 0.125f);
        floater(s, ball(s, N_("Bola"), v3_add(at, v3(0.3f, 0.6f, 1.8f)), 0.25f), true, 600.0f, 4.18879f * 0.015625f);
        floater(s, box(s, N_("Caixa pesada"), v3_add(at, v3(1.0f, -0.6f, 1.5f)), v3(0.4f, 0.4f, 0.4f)), false, 2500.0f, 0.064f);
        break;
    }
    case LQP_WAVES: {
        d = box(s, N_("Domínio"), v3_add(at, v3(0, 0, 0.75f)), v3(6, 2, 1.5f));
        domain(s, d, 96, liquid_material(s, LM_WATER));
        flow(s, box(s, N_("Água"), v3_add(at, v3(0, 0, 0.25f)), v3(6, 2, 0.5f)), LIQ_FLOW_GEOMETRY);
        int p = box(s, N_("Batedor"), v3_add(at, v3(-2.8f, 0, 0.6f)), v3(0.15f, 2.2f, 1.2f));
        effector(s, p);
        key_swing(s, p, v3_add(at, v3(-2.85f, 0, 0.6f)), v3_add(at, v3(-2.45f, 0, 0.6f)), 32);
        break;
    }
    }
    if (d >= 0) {
        LiquidSettings* dl = liquid_settings_of(s, d);
        if (dl) dl->frame_start = s->frame_start, dl->frame_end = s->frame_end;
        scene_select_only(s, d);
    }
    return d;
}

int liquid_quick(Scene* s) {
    int sel[256], n = 0;
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < s->object_count && n < 256; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || o->type != OBJ_MESH) continue;
        const LiquidSettings* ls = liquid_settings_of(s, i);
        if (ls && ls->role == LIQ_DOMAIN) continue;
        vec3 a, b;
        object_world_bounds(s, o, &a, &b);
        lo = v3_min(lo, a), hi = v3_max(hi, b);
        sel[n++] = i;
    }
    if (!n) return -1;
    for (int k = 0; k < n; k++) {
        LiquidSettings* ls = liquid_settings_of(s, sel[k]);
        if (!ls || ls->role != LIQ_FLOW) flow(s, sel[k], LIQ_FLOW_GEOMETRY);
    }
    // the domain as Blender's Quick Liquid makes it (object_quick_effects.py): centred 1 m below the objects' box, its
    // half size that box's plus 1 m around and 2 m in height (room to fall and spread)
    vec3 center = v3_add(v3_scale(v3_add(lo, hi), 0.5f), v3(0, 0, -1.0f));
    vec3 half = v3_add(v3_scale(v3_sub(hi, lo), 0.5f), v3(1.0f, 1.0f, 2.0f));
    int d = box(s, N_("Domínio do líquido"), center, v3_scale(half, 2.0f));
    if (d < 0) return -1;
    domain(s, d, 64, liquid_material(s, LM_WATER));
    LiquidSettings* dl = liquid_settings_of(s, d);
    if (dl) dl->frame_start = s->frame_start, dl->frame_end = s->frame_end;
    scene_select_only(s, d);
    return d;
}

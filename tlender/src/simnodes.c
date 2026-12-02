// Simulation nodes (simnodes.h): the node types, the sync of the tree with the scene's simulation objects, the trees
// made from the scene (adopt) and the templates.
#include "simnodes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "comp_nodes.h"
#include "granular.h"
#include "i18n.h"
#include "liquid.h"
#include "liquid_presets.h"
#include "material.h"
#include "material_presets.h"
#include "mesh.h"
#include "modifier.h"
#include "modifier_types.h"
#include "particles.h"
#include "physics.h"
#include "scene.h"
#include "smoke_presets.h"
#include "volume_object.h"

// ======================================================================================================================
// Node types
// ======================================================================================================================

static NodeDef g_sdefs[SIM_NODE_TYPE_COUNT];
static const char* g_desc[SIM_NODE_TYPE_COUNT];
static bool g_ready;

#define N_ITEMS(a) ((int)(sizeof(a) / sizeof((a)[0])))
#define BIG 1e9f

static NodeDef* def_begin(int type, const char* idname, const char* label, int category, float width, const char* desc) {
    NodeDef* d = &g_sdefs[type - SIM_NODE_FIRST];
    memset(d, 0, sizeof *d);
    d->type = type;
    d->idname = idname;
    d->label = label;
    d->category = category;
    d->width = width;
    g_desc[type - SIM_NODE_FIRST] = desc;
    return d;
}
// A setting (a field, no socket): `name` is the setting's name in the target's "name=value" list ("_x": the sync
// handles it itself).
static SocketDef* setting(NodeDef* d, const char* name, const char* label, int type, float v, float lo, float hi, int flags) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
    s->flags = (uint16_t)(flags | SOCKF_NO_LINK);
    s->def[0] = s->def[1] = s->def[2] = v;
    s->def[3] = 1.0f;
    s->min = lo;
    s->max = hi;
    s->panel = (uint8_t)d->npanels;
    return s;
}
static void s_float(NodeDef* d, const char* n, const char* l, float v, float lo, float hi) { setting(d, n, l, SOCK_FLOAT, v, lo, hi, 0); }
static void s_fac(NodeDef* d, const char* n, const char* l, float v) { setting(d, n, l, SOCK_FLOAT, v, 0, 1, SOCKF_FACTOR); }
static void s_int(NodeDef* d, const char* n, const char* l, int v, int lo, int hi) { setting(d, n, l, SOCK_FLOAT, (float)v, (float)lo, (float)hi, SOCKF_INT); }
static void s_bool(NodeDef* d, const char* n, const char* l, bool v) { setting(d, n, l, SOCK_FLOAT, v ? 1.0f : 0.0f, 0, 1, SOCKF_BOOL); }
static void s_angle(NodeDef* d, const char* n, const char* l, float v) { setting(d, n, l, SOCK_FLOAT, v, 0, 1.5707964f, SOCKF_ANGLE); }
static void s_vec(NodeDef* d, const char* n, const char* l, float lo, float hi) { setting(d, n, l, SOCK_VECTOR, 0, lo, hi, 0); }
static void s_color(NodeDef* d, const char* n, const char* l, float v) { setting(d, n, l, SOCK_COLOR, v, 0, 1, 0); }
static void s_menu(NodeDef* d, const char* n, const char* l, const char* const* items, const int* values, int count, int def) {
    SocketDef* s = setting(d, n, l, SOCK_FLOAT, (float)def, 0, 0, SOCKF_MENU);
    s->items = items;
    s->item_values = values;
    s->nitems = count;
}
// A flow input (many links) / output of a kind.
static void flow_in(NodeDef* d, const char* name, const char* label, int kind, bool multi) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->flags = (uint16_t)(SOCKF_HIDE_VALUE | (multi ? SOCKF_MULTI : 0));
    s->kind = (uint8_t)kind;
    s->panel = (uint8_t)d->npanels;
}
static void flow_out(NodeDef* d, const char* name, const char* label, int kind) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->kind = (uint8_t)kind;
}
static void panel(NodeDef* d, const char* label) { d->panels[d->npanels++] = label; }

static const char* const PRIMS[] = { "Esfera", "Caixa", "Cilindro", "Cone", "Toro", "Cápsula" };
static const int PRIM_VALUES[] = { 1, 2, 3, 4, 5, 6 }; // SmokeShape
static const char* const EMIT_MODES[] = { "Somar", "Máximo", "Definir" };
static const char* const FLOW_BEHAVIORS[] = { "Contínuo", "Preencher uma vez" };
static const int FLOW_BEHAVIOR_VALUES[] = { 0, 2 }; // LIQ_FLOW_INFLOW, LIQ_FLOW_GEOMETRY
static const char* const FLOW_SOURCES[] = { "Volume", "Superfície" };
static const char* const WALLS[] = { "Abertas", "Chão fechado", "Todas fechadas" };
static const int WALL_VALUES[] = { 0, 16, 63 };
static const char* const DEVICES[] = { "Automático", "CPU", "GPU" };
static const char* const FIRE_COLORS[] = { "Natural", "Quente", "Explosão", "Azul", "Verde", "Roxo" };
static const char* const BORDERS[] = { "Todas fechadas", "Aberto em cima", "Abertas" };
static const int BORDER_VALUES[] = { 63, 31, 0 };
static const char* const LIQ_DISPLAYS[] = { "Superfície", "Partículas", "Ambas" };
static const char* const GRAN_MATS[] = { "Areia", "Areia molhada", "Terra", "Lama", "Neve", "Cascalho" };
static const char* const GRAN_MODES[] = { "Partículas", "Rastros" };
static const char* const PART_PHYS[] = { "Nenhuma", "Newtoniana" };
static const char* const EXPORT_FORMATS[] = { "OpenVDB", "PLY de partículas", "PLY com whitewater" };

static void solver_inputs(NodeDef* d, int emit_kind, int mod_kind) {
    if (emit_kind) flow_in(d, "Emitters", "Emissores", emit_kind, true);
    flow_in(d, "Forces", "Forças", SIMF_FORCE, true);
    flow_in(d, "Colliders", "Colisores", SIMF_COLLIDER, true);
    if (mod_kind) flow_in(d, "Modifiers", "Modificadores", mod_kind, true);
}

static void build(void) {
    NodeDef* d;
    // --- Shapes ---
    d = def_begin(SIM_NODE_SHAPE_PRIMITIVE, "TlSimNodeShapePrimitive", "Forma primitiva", NODECAT_SIM_SHAPE, 160,
                  N_("Cria um objeto com uma forma simples (esfera, caixa...): mova e escale na vista 3D"));
    s_menu(d, "_shape", "Forma", PRIMS, PRIM_VALUES, N_ITEMS(PRIMS), 1);
    flow_out(d, "Shape", "Forma", SIMF_SHAPE);

    d = def_begin(SIM_NODE_SHAPE_OBJECT, "TlSimNodeShapeObject", "Objeto", NODECAT_SIM_SHAPE, 170,
                  N_("Usa uma malha ou curva da cena como forma (emissor ou colisor)"));
    flow_out(d, "Shape", "Forma", SIMF_SHAPE);

    d = def_begin(SIM_NODE_SHAPE_PARTICLES, "TlSimNodeShapeParticles", "Partículas (forma)", NODECAT_SIM_SHAPE, 170,
                  N_("As partículas de um objeto como forma: o gás sai de uma esfera em volta de cada partícula"));
    s_float(d, "particle_radius", "Raio", 0.05f, 0.001f, 10.0f);
    flow_out(d, "Shape", "Forma", SIMF_SHAPE);

    // --- Emitters ---
    d = def_begin(SIM_NODE_GAS_EMITTER, "TlSimNodeGasEmitter", "Emissor de gás", NODECAT_SIM_EMITTER, 190,
                  N_("Emite fumaça, calor, combustível e chama pelas formas ligadas"));
    flow_in(d, "Shapes", "Formas", SIMF_SHAPE, true);
    s_menu(d, "mode", "Modo", EMIT_MODES, NULL, N_ITEMS(EMIT_MODES), 1);
    s_float(d, "density", "Densidade", 1, 0, 1000);
    s_float(d, "temperature", "Temperatura", 1, -100, 1000);
    s_float(d, "fuel", "Combustível", 0, 0, 1000);
    s_float(d, "flame", "Chama", 0, 0, 1000);
    panel(d, "Velocidade");
    s_float(d, "velocity_normal", "Velocidade normal", 0, -1000, 1000);
    s_float(d, "velocity_factor", "Fator do objeto", 1, -100, 100);
    s_vec(d, "velocity", "Velocidade inicial", -1000, 1000);
    s_fac(d, "velocity_influence", "Influência", 1);
    panel(d, "Detalhe");
    s_float(d, "surface_thickness", "Espessura da superfície", 0.05f, 0, 100);
    s_fac(d, "noise", "Ruído", 0);
    s_float(d, "noise_scale", "Escala do ruído", 0.2f, 0.001f, 100);
    s_float(d, "expansion", "Expansão", 0, 0, 1000);
    panel(d, "Tempo");
    s_int(d, "frame_start", "Quadro inicial", 1, -100000, 100000);
    s_int(d, "frame_end", "Quadro final", 0, -100000, 100000);
    s_float(d, "burst_interval", "Intervalo das rajadas", 0, 0, 1000);
    s_float(d, "burst_duration", "Duração da rajada", 0.1f, 0, 1000);
    flow_out(d, "Emitter", "Emissor", SIMF_EMIT_GAS);

    d = def_begin(SIM_NODE_LIQUID_EMITTER, "TlSimNodeLiquidEmitter", "Emissor de líquido", NODECAT_SIM_EMITTER, 190,
                  N_("Enche de líquido o volume das formas uma vez, ou emite sem parar"));
    flow_in(d, "Shapes", "Formas", SIMF_SHAPE, true);
    s_menu(d, "flow_behavior", "Emissão", FLOW_BEHAVIORS, FLOW_BEHAVIOR_VALUES, N_ITEMS(FLOW_BEHAVIORS), 0);
    s_menu(d, "flow_source", "Origem", FLOW_SOURCES, NULL, N_ITEMS(FLOW_SOURCES), 0);
    s_float(d, "surface_distance", "Espessura", 0, 0, 100);
    s_bool(d, "use_initial_velocity", "Velocidade inicial", false);
    s_vec(d, "initial_velocity", "Velocidade", -1000, 1000);
    s_float(d, "normal_factor", "Velocidade normal", 0, -1000, 1000);
    s_float(d, "source_factor", "Fator do objeto", 1, -100, 100);
    panel(d, "Material");
    s_float(d, "flow_viscosity", "Viscosidade (m²/s)", 0, 0, 1000);
    s_float(d, "flow_lifetime", "Vida (s)", 0, 0, 100000);
    flow_out(d, "Emitter", "Emissor", SIMF_EMIT_LIQUID);

    d = def_begin(SIM_NODE_LIQUID_DRAIN, "TlSimNodeLiquidDrain", "Dreno", NODECAT_SIM_EMITTER, 170,
                  N_("Tira o líquido que entra nas formas"));
    flow_in(d, "Shapes", "Formas", SIMF_SHAPE, true);
    s_menu(d, "flow_source", "Origem", FLOW_SOURCES, NULL, N_ITEMS(FLOW_SOURCES), 0);
    s_float(d, "surface_distance", "Espessura", 0, 0, 100);
    flow_out(d, "Emitter", "Emissor", SIMF_EMIT_LIQUID);

    d = def_begin(SIM_NODE_PARTICLE_EMITTER, "TlSimNodeParticleEmitter", "Emissor de partículas", NODECAT_SIM_EMITTER, 190,
                  N_("Emite partículas das malhas ligadas (um sistema de partículas em cada uma)"));
    flow_in(d, "Shapes", "Formas", SIMF_SHAPE, true);
    s_int(d, "count", "Quantidade", 1000, 1, 100000000);
    s_float(d, "frame_start", "Início", 1, -100000, 100000);
    s_float(d, "frame_end", "Fim", 200, -100000, 100000);
    s_float(d, "lifetime", "Vida (quadros)", 50, 1, 100000);
    s_fac(d, "lifetime_random", "Vida aleatória", 0);
    s_float(d, "normal_factor", "Velocidade normal", 1, -1000, 1000);
    s_float(d, "factor_random", "Velocidade aleatória", 0, 0, 1000);
    s_float(d, "particle_size", "Tamanho", 0.05f, 0.0001f, 100);
    s_fac(d, "size_random", "Tamanho aleatório", 0);
    flow_out(d, "Emitter", "Emissor", SIMF_EMIT_PARTICLES);

    // --- Forces ---
    d = def_begin(SIM_NODE_FORCE_NOISE, "TlSimNodeForceNoise", "Ruído", NODECAT_SIM_FORCE, 160,
                  N_("Turbulência: um campo de força que agita gás, líquido, terreno e partículas"));
    s_float(d, "strength", "Força", 1, -100000, 100000);
    s_float(d, "size", "Tamanho", 1, 0, 1000);
    s_float(d, "flow", "Fluxo", 0, 0, 100);
    s_int(d, "seed", "Semente", 46, 0, 100000);
    flow_out(d, "Force", "Força", SIMF_FORCE);

    d = def_begin(SIM_NODE_FORCE_WIND, "TlSimNodeForceWind", "Vento", NODECAT_SIM_FORCE, 160,
                  N_("Uma força constante na direção Z do objeto (gire o vazio na vista 3D)"));
    s_float(d, "strength", "Força", 1, -100000, 100000);
    s_float(d, "flow", "Fluxo", 1, 0, 100);
    s_fac(d, "noise", "Ruído", 0);
    flow_out(d, "Force", "Força", SIMF_FORCE);

    d = def_begin(SIM_NODE_FORCE_VORTEX, "TlSimNodeForceVortex", "Vórtice", NODECAT_SIM_FORCE, 160,
                  N_("Gira o que está em volta do eixo Z do objeto"));
    s_float(d, "strength", "Força", 1, -100000, 100000);
    s_float(d, "flow", "Fluxo", 0, 0, 100);
    flow_out(d, "Force", "Força", SIMF_FORCE);

    d = def_begin(SIM_NODE_FORCE_POINT, "TlSimNodeForcePoint", "Força pontual", NODECAT_SIM_FORCE, 160,
                  N_("Atrai (força negativa) ou repele a partir do ponto do objeto"));
    s_float(d, "strength", "Força", 1, -100000, 100000);
    s_float(d, "falloff_power", "Queda", 0, 0, 10);
    s_bool(d, "use_max_distance", "Distância máxima", false);
    s_float(d, "distance_max", "Distância", 1, 0, 100000);
    flow_out(d, "Force", "Força", SIMF_FORCE);

    d = def_begin(SIM_NODE_FORCE_DRAG, "TlSimNodeForceDrag", "Arrasto", NODECAT_SIM_FORCE, 160,
                  N_("Freia o movimento (resistência do ar) perto do objeto"));
    s_float(d, "damping", "Linear", 1, 0, 100000);
    s_float(d, "strength", "Quadrático", 1, 0, 100000);
    flow_out(d, "Force", "Força", SIMF_FORCE);

    // --- Colliders ---
    d = def_begin(SIM_NODE_COLLIDER, "TlSimNodeCollider", "Colisor", NODECAT_SIM_COLLIDER, 180,
                  N_("As formas ligadas bloqueiam o gás, o líquido, o terreno e as partículas"));
    flow_in(d, "Shapes", "Formas", SIMF_SHAPE, true);
    s_fac(d, "_friction", "Atrito", 0);
    s_float(d, "_thickness", "Espessura", 0, 0, 100);
    s_fac(d, "_adhesion", "Adesão (líquido)", 0);
    s_bool(d, "_buoyancy", "Flutua (corpo rígido)", false);
    s_bool(d, "_invert", "Recipiente (o líquido fica dentro)", false);
    s_bool(d, "_planar", "Fino", false);
    flow_out(d, "Collider", "Colisor", SIMF_COLLIDER);

    // --- Modifiers ---
    d = def_begin(SIM_NODE_COMBUSTION, "TlSimNodeCombustion", "Combustão", NODECAT_SIM_MODIFIER, 190,
                  N_("Como o combustível queima: ignição, calor, chama, fumaça e expansão (explosões)"));
    s_float(d, "ignition_temperature", "Ignição", 0.6f, -100, 100);
    s_float(d, "burn_rate", "Taxa de queima", 6, 0, 1000);
    s_float(d, "heat_release", "Calor liberado", 2, 0, 1000);
    s_float(d, "flame_gain", "Chama", 6, 0, 1000);
    s_float(d, "smoke_gain", "Fumaça", 1, 0, 1000);
    s_float(d, "expansion", "Expansão", 0.5f, 0, 1000);
    flow_out(d, "Modifier", "Modificador", SIMF_MOD_GAS);

    d = def_begin(SIM_NODE_DISSIPATION, "TlSimNodeDissipation", "Dissipação", NODECAT_SIM_MODIFIER, 190,
                  N_("Quanto a fumaça, o calor e a chama somem por segundo"));
    s_float(d, "temperature_cooling", "Resfriamento", 1.2f, 0, 1000);
    s_float(d, "smoke_dissipation", "Fumaça", 0.05f, 0, 1000);
    s_float(d, "flame_dissipation", "Chama", 8, 0, 1000);
    s_float(d, "fuel_dissipation", "Combustível", 0, 0, 1000);
    s_float(d, "velocity_damping", "Amortecimento", 0, 0, 1000);
    flow_out(d, "Modifier", "Modificador", SIMF_MOD_GAS);

    d = def_begin(SIM_NODE_TURBULENCE, "TlSimNodeTurbulence", "Turbulência", NODECAT_SIM_MODIFIER, 190,
                  N_("Detalhe do gás: vorticidade e ruído curl só onde há fumaça ou calor"));
    s_float(d, "vorticity", "Vorticidade", 0.4f, 0, 100);
    s_float(d, "noise_strength", "Ruído", 0.8f, 0, 1000);
    s_float(d, "noise_scale", "Escala", 0.4f, 0.001f, 1000);
    s_float(d, "noise_speed", "Velocidade", 1, 0, 100);
    s_int(d, "noise_octaves", "Oitavas", 2, 1, 8);
    s_fac(d, "noise_mask", "Máscara", 1);
    flow_out(d, "Modifier", "Modificador", SIMF_MOD_GAS);

    d = def_begin(SIM_NODE_WHITEWATER, "TlSimNodeWhitewater", "Whitewater", NODECAT_SIM_MODIFIER, 190,
                  N_("Respingos, espuma e bolhas onde o líquido quebra"));
    s_bool(d, "ww_spray", "Respingos", true);
    s_bool(d, "ww_foam", "Espuma", true);
    s_bool(d, "ww_bubbles", "Bolhas", true);
    s_float(d, "ww_trapped_air_rate", "Ar preso", 40, 0, 100000);
    s_float(d, "ww_wave_crest_rate", "Cristas", 40, 0, 100000);
    s_float(d, "ww_lifetime_min", "Vida mínima (s)", 1, 0, 1000);
    s_float(d, "ww_lifetime_max", "Vida máxima (s)", 4, 0, 1000);
    s_int(d, "ww_max", "Máximo (milhões)", 2, 0, 100);
    flow_out(d, "Modifier", "Modificador", SIMF_MOD_LIQUID);

    d = def_begin(SIM_NODE_LIQUID_SURFACE, "TlSimNodeLiquidSurface", "Superfície do líquido", NODECAT_SIM_MODIFIER, 190,
                  N_("A malha da superfície: resolução, raio das partículas e suavização"));
    s_bool(d, "mesh_on", "Malha", true);
    s_int(d, "mesh_scale", "Resolução (x da grade)", 2, 1, 8);
    s_float(d, "mesh_radius", "Raio", 1, 0.1f, 10);
    s_int(d, "mesh_smooth", "Suavizar", 2, 0, 20);
    s_int(d, "mesh_smooth_vertices", "Relaxar", 6, 0, 50);
    s_float(d, "mesh_dilate", "Inflar", 0, -10, 10);
    flow_out(d, "Modifier", "Modificador", SIMF_MOD_LIQUID);

    // --- Solvers ---
    d = def_begin(SIM_NODE_GAS, "TlSimNodeGas", "Simulação de gás", NODECAT_SIM_SOLVER, 210,
                  N_("Fogo, fumaça e explosões num domínio (um objeto Volume: mova e escale a caixa na vista 3D)"));
    solver_inputs(d, SIMF_EMIT_GAS, SIMF_MOD_GAS);
    s_float(d, "voxel_size", "Tamanho do voxel", 0.05f, 0.001f, 100);
    s_int(d, "max_resolution", "Resolução máxima", 256, 8, 2048);
    s_bool(d, "adaptive", "Domínio adaptativo", true);
    s_menu(d, "closed_walls", "Paredes", WALLS, WALL_VALUES, N_ITEMS(WALLS), 0);
    s_menu(d, "device", "Dispositivo", DEVICES, NULL, N_ITEMS(DEVICES), 0);
    panel(d, "Movimento");
    s_float(d, "buoyancy_heat", "Flutuação do calor", 1, -100, 100);
    s_float(d, "buoyancy_density", "Peso da fumaça", 0, -100, 100);
    s_float(d, "gravity_scale", "Gravidade", 1, -100, 100);
    s_vec(d, "wind", "Vento", -1000, 1000);
    s_float(d, "time_scale", "Escala de tempo", 1, 0, 100);
    s_int(d, "substeps", "Subpassos", 1, 1, 64);
    panel(d, "Aparência");
    s_menu(d, "fire_color", "Cor do fogo", FIRE_COLORS, NULL, N_ITEMS(FIRE_COLORS), 0);
    s_color(d, "smoke_color", "Cor da fumaça", 0.6f);
    panel(d, "Cache");
    s_int(d, "frame_start", "Quadro inicial", 1, -100000, 100000);
    s_int(d, "frame_end", "Quadro final", 250, -100000, 100000);
    flow_out(d, "Simulation", "Simulação", SIMF_SIM);

    d = def_begin(SIM_NODE_LIQUID, "TlSimNodeLiquid", "Simulação de líquido", NODECAT_SIM_SOLVER, 210,
                  N_("Água, mel, lava... (FLIP na GPU) dentro de uma caixa: mova e escale o domínio na vista 3D"));
    solver_inputs(d, SIMF_EMIT_LIQUID, SIMF_MOD_LIQUID);
    s_int(d, "resolution", "Resolução", 64, 8, 2048);
    s_menu(d, "borders", "Paredes", BORDERS, BORDER_VALUES, N_ITEMS(BORDERS), 0);
    s_bool(d, "use_gpu", "GPU", true);
    s_fac(d, "flip_ratio", "FLIP / APIC", 0.97f);
    s_int(d, "particles_per_axis", "Partículas por eixo", 2, 1, 4);
    panel(d, "Viscosidade e tensão");
    s_bool(d, "use_viscosity", "Viscosidade", false);
    s_float(d, "viscosity", "Viscosidade (m²/s)", 1e-6f, 0, 1000);
    s_float(d, "surface_tension", "Tensão superficial", 0, 0, 100);
    panel(d, "Movimento");
    s_float(d, "time_scale", "Escala de tempo", 1, 0, 100);
    s_menu(d, "display", "Exibição", LIQ_DISPLAYS, NULL, N_ITEMS(LIQ_DISPLAYS), 0);
    panel(d, "Cache");
    s_int(d, "frame_start", "Quadro inicial", 1, -100000, 100000);
    s_int(d, "frame_end", "Quadro final", 250, -100000, 100000);
    flow_out(d, "Simulation", "Simulação", SIMF_SIM);

    d = def_begin(SIM_NODE_TERRAIN, "TlSimNodeTerrain", "Terreno deformável", NODECAT_SIM_SOLVER, 210,
                  N_("Areia, terra, lama e neve que afundam e escorrem onde os colisores tocam"));
    solver_inputs(d, 0, 0);
    s_menu(d, "material", "Material", GRAN_MATS, NULL, N_ITEMS(GRAN_MATS), 0);
    s_menu(d, "mode", "Modo", GRAN_MODES, NULL, N_ITEMS(GRAN_MODES), 0);
    s_float(d, "cell_size", "Célula (m)", 0.04f, 0.005f, 10);
    s_angle(d, "friction_angle", "Atrito interno", 0.576f);
    s_fac(d, "cohesion", "Coesão", 0);
    s_fac(d, "wetness", "Umidade", 0);
    s_fac(d, "adhesion", "Adesão", 0);
    s_float(d, "active_depth", "Profundidade ativa", 0.25f, 0, 100);
    panel(d, "Rastros");
    s_fac(d, "elasticity", "Elasticidade", 0);
    s_fac(d, "compaction", "Compactação", 0.5f);
    panel(d, "Cache");
    s_int(d, "frame_start", "Quadro inicial", 1, -100000, 100000);
    s_int(d, "frame_end", "Quadro final", 250, -100000, 100000);
    flow_out(d, "Simulation", "Simulação", SIMF_SIM);

    d = def_begin(SIM_NODE_PARTICLES, "TlSimNodeParticles", "Simulação de partículas", NODECAT_SIM_SOLVER, 200,
                  N_("A física das partículas dos emissores ligados (milhões, na GPU)"));
    solver_inputs(d, SIMF_EMIT_PARTICLES, 0);
    s_menu(d, "physics_type", "Física", PART_PHYS, NULL, N_ITEMS(PART_PHYS), 1);
    s_float(d, "mass", "Massa", 1, 0.0001f, 100000);
    s_float(d, "drag_factor", "Arrasto", 0, 0, 1);
    s_float(d, "brownian_factor", "Browniano", 0, 0, 1000);
    s_fac(d, "damping", "Amortecimento", 0);
    s_fac(d, "ew.gravity", "Gravidade", 1);
    s_int(d, "subframes", "Subquadros", 0, 0, 1000);
    flow_out(d, "Simulation", "Simulação", SIMF_SIM);

    // --- Outputs ---
    d = def_begin(SIM_NODE_MATERIAL, "TlSimNodeMaterial", "Material", NODECAT_SIM_OUTPUT, 200,
                  N_("O material do domínio (gás ou líquido), editado no Editor de shader"));
    flow_in(d, "Simulation", "Simulação", SIMF_SIM, false);

    d = def_begin(SIM_NODE_EXPORT, "TlSimNodeExport", "Exportar", NODECAT_SIM_OUTPUT, 210,
                  N_("Grava os quadros da simulação em arquivos (OpenVDB, PLY) para outros programas"));
    flow_in(d, "Simulation", "Simulação", SIMF_SIM, false);
    s_menu(d, "_format", "Formato", EXPORT_FORMATS, NULL, N_ITEMS(EXPORT_FORMATS), 0);
}

static void ensure(void) {
    if (g_ready) return;
    g_ready = true;
    build();
}

const NodeDef* simnode_def(int type) {
    ensure();
    if (type < SIM_NODE_FIRST || type >= SIM_NODE_END) return NULL;
    const NodeDef* d = &g_sdefs[type - SIM_NODE_FIRST];
    return d->idname ? d : NULL;
}

const NodeDef* simnode_def_by_idname(const char* idname) {
    ensure();
    for (int i = 0; i < SIM_NODE_TYPE_COUNT; i++)
        if (g_sdefs[i].idname && strcmp(g_sdefs[i].idname, idname) == 0) return &g_sdefs[i];
    return NULL;
}

int simnode_add_list(const NodeDef** out, int cap) {
    ensure();
    int n = 0;
    for (int i = 0; i < SIM_NODE_TYPE_COUNT && n < cap; i++)
        if (g_sdefs[i].idname) out[n++] = &g_sdefs[i];
    return n;
}

bool simnode_type_supported(int type) { return simnode_def(type) != NULL; }

const char* simnode_description(int type) {
    ensure();
    return type >= SIM_NODE_FIRST && type < SIM_NODE_END ? g_desc[type - SIM_NODE_FIRST] : NULL;
}

int simnode_name_kind(int type) {
    switch (type) {
    case SIM_NODE_SHAPE_PRIMITIVE:
    case SIM_NODE_FORCE_NOISE:
    case SIM_NODE_FORCE_WIND:
    case SIM_NODE_FORCE_VORTEX:
    case SIM_NODE_FORCE_POINT:
    case SIM_NODE_FORCE_DRAG:
    case SIM_NODE_GAS:
    case SIM_NODE_LIQUID:
    case SIM_NODE_TERRAIN: return SIMN_OWNED_OBJECT;
    case SIM_NODE_SHAPE_OBJECT:
    case SIM_NODE_SHAPE_PARTICLES: return SIMN_OBJECT;
    case SIM_NODE_MATERIAL: return SIMN_MATERIAL;
    case SIM_NODE_EXPORT: return SIMN_PATH;
    case SIM_NODE_PARTICLE_EMITTER: return SIMN_PSYSTEM;
    default: return SIMN_NONE;
    }
}

int simnode_solver(int type) {
    switch (type) {
    case SIM_NODE_GAS: return SIM_SOLVER_GAS;
    case SIM_NODE_LIQUID: return SIM_SOLVER_LIQUID;
    case SIM_NODE_TERRAIN: return SIM_SOLVER_TERRAIN;
    case SIM_NODE_PARTICLES: return SIM_SOLVER_PARTICLES;
    default: return -1;
    }
}

uint32_t simnode_flow_color(int kind) {
#define C32(r, g, b) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | 0xFF000000u)
    switch (kind) {
    case SIMF_SHAPE: return C32(170, 120, 230);
    case SIMF_EMIT_GAS: return C32(240, 140, 50);
    case SIMF_EMIT_LIQUID: return C32(70, 160, 240);
    case SIMF_EMIT_PARTICLES: return C32(230, 200, 80);
    case SIMF_FORCE: return C32(90, 200, 220);
    case SIMF_COLLIDER: return C32(170, 170, 170);
    case SIMF_MOD_GAS: return C32(230, 100, 90);
    case SIMF_MOD_LIQUID: return C32(120, 210, 255);
    case SIMF_SIM: return C32(99, 199, 99);
    default: return C32(99, 199, 99);
    }
#undef C32
}

static int socket_index(const NodeDef* d, const char* name) {
    for (int i = 0; i < d->nin; i++)
        if (d->in[i].name && strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

bool simnode_input_available(const Node* n, int sock) {
    const NodeDef* d = simnode_def(n->type);
    if (!d || sock < 0 || sock >= d->nin) return false;
    const char* name = d->in[sock].name;
    int k;
    if (n->type == SIM_NODE_LIQUID && strcmp(name, "viscosity") == 0 && (k = socket_index(d, "use_viscosity")) >= 0)
        return n->in[k][0] != 0.0f;
    if (n->type == SIM_NODE_LIQUID_EMITTER && strcmp(name, "initial_velocity") == 0 && (k = socket_index(d, "use_initial_velocity")) >= 0)
        return n->in[k][0] != 0.0f;
    if (n->type == SIM_NODE_FORCE_POINT && strcmp(name, "distance_max") == 0 && (k = socket_index(d, "use_max_distance")) >= 0)
        return n->in[k][0] != 0.0f;
    if (n->type == SIM_NODE_TERRAIN && (strcmp(name, "elasticity") == 0 || strcmp(name, "compaction") == 0) &&
        (k = socket_index(d, "mode")) >= 0)
        return n->in[k][0] == (float)GRAN_MODE_TRAILS;
    return true;
}

// ======================================================================================================================
// "name=value" lists: a node's settings to its target and back
// ======================================================================================================================

static bool is_param(const SocketDef* s) { return s->name && s->name[0] != '_' && s->type != SOCK_SHADER; }

// The value a menu socket keeps (its item's value) as the target's text: the terrain's menus are names.
static void menu_text(int type, const char* name, int value, char* out, int cap) {
    if (type == SIM_NODE_TERRAIN && strcmp(name, "material") == 0) {
        const char* id = granular_material_id(value);
        snprintf(out, (size_t)cap, "%s", id ? id : "SAND");
    } else if (type == SIM_NODE_TERRAIN && strcmp(name, "mode") == 0) {
        snprintf(out, (size_t)cap, "%s", value == GRAN_MODE_TRAILS ? "TRAILS" : "PARTICLES");
    } else {
        snprintf(out, (size_t)cap, "%d", value);
    }
}

// Appends the node's settings ("name=value;...") to out.
static void node_params(const Node* n, char* out, int cap) {
    const NodeDef* d = simnode_def(n->type);
    if (!d) return;
    int len = (int)strlen(out);
    for (int i = 0; i < d->nin && len < cap - 1; i++) {
        const SocketDef* s = &d->in[i];
        if (!is_param(s)) continue;
        const float* v = n->in[i];
        char val[96];
        if (s->flags & SOCKF_MENU) menu_text(n->type, s->name, (int)lroundf(v[0]), val, sizeof val);
        else if (s->flags & (SOCKF_INT | SOCKF_BOOL)) snprintf(val, sizeof val, "%d", (int)lroundf(v[0]));
        else if (s->type == SOCK_VECTOR || s->type == SOCK_COLOR) snprintf(val, sizeof val, "%.9g,%.9g,%.9g", v[0], v[1], v[2]);
        else snprintf(val, sizeof val, "%.9g", v[0]);
        int w = snprintf(out + len, (size_t)(cap - len), "%s%s=%s", len ? ";" : "", s->name, val);
        if (w > 0) len += w;
    }
}

// The value of `name` in a list ("" when missing): false when missing.
static bool list_value(const char* list, const char* name, char* out, int cap) {
    size_t nl = strlen(name);
    for (const char* p = list; p && *p;) {
        const char* e = strchr(p, ';');
        size_t len = e ? (size_t)(e - p) : strlen(p);
        if (len > nl && strncmp(p, name, nl) == 0 && p[nl] == '=') {
            size_t vl = len - nl - 1;
            if (vl >= (size_t)cap) vl = (size_t)cap - 1;
            memcpy(out, p + nl + 1, vl);
            out[vl] = 0;
            return true;
        }
        p = e ? e + 1 : NULL;
    }
    return false;
}

// Reads the node's settings from a list (the target's current values); true when a value changed.
static bool node_read_params(Node* n, const char* list) {
    const NodeDef* d = simnode_def(n->type);
    if (!d) return false;
    bool changed = false;
    for (int i = 0; i < d->nin; i++) {
        const SocketDef* s = &d->in[i];
        if (!is_param(s)) continue;
        char val[128];
        if (!list_value(list, s->name, val, sizeof val)) continue;
        float v[3] = { n->in[i][0], n->in[i][1], n->in[i][2] };
        if (s->type == SOCK_VECTOR || s->type == SOCK_COLOR) {
            char* end = val;
            for (int k = 0; k < 3; k++) {
                v[k] = strtof(end, &end);
                if (*end == ',') end++;
            }
        } else {
            char* end = NULL;
            float f = strtof(val, &end);
            if (end == val) { // a name (the terrain's menus)
                int m = granular_material_from_id(val);
                f = m >= 0 ? (float)m : strcmp(val, "TRAILS") == 0 ? (float)GRAN_MODE_TRAILS : 0.0f;
            }
            v[0] = (s->flags & (SOCKF_INT | SOCKF_BOOL | SOCKF_MENU)) ? (float)lroundf(f) : f;
        }
        int nc = (s->type == SOCK_VECTOR || s->type == SOCK_COLOR) ? 3 : 1;
        for (int k = 0; k < nc; k++)
            if (n->in[i][k] != v[k]) {
                n->in[i][k] = v[k];
                changed = true;
            }
    }
    return changed;
}

void simnode_init_defaults(Node* n) {
    // the settings' real defaults (the solvers' own: one place for the numbers)
    char list[4096] = "";
    switch (n->type) {
    case SIM_NODE_GAS:
    case SIM_NODE_COMBUSTION:
    case SIM_NODE_DISSIPATION:
    case SIM_NODE_TURBULENCE: {
        SmokeDomain sd;
        smoke_domain_defaults(&sd);
        smoke_domain_params(&sd, list, sizeof list);
        break;
    }
    case SIM_NODE_GAS_EMITTER: {
        SmokeObject so;
        smoke_object_defaults(&so);
        smoke_object_params(&so, list, sizeof list);
        break;
    }
    case SIM_NODE_LIQUID:
    case SIM_NODE_WHITEWATER:
    case SIM_NODE_LIQUID_SURFACE:
    case SIM_NODE_LIQUID_EMITTER:
    case SIM_NODE_LIQUID_DRAIN: {
        LiquidSettings ls;
        liquid_settings_defaults(&ls, n->type == SIM_NODE_LIQUID_EMITTER || n->type == SIM_NODE_LIQUID_DRAIN ? LIQ_FLOW : LIQ_DOMAIN);
        liquid_params(&ls, list, sizeof list);
        break;
    }
    case SIM_NODE_TERRAIN: {
        GranularSettings gs;
        granular_settings_defaults(&gs, GRAN_SAND);
        snprintf(list, sizeof list, "cell_size=%.9g;friction_angle=%.9g;cohesion=%.9g;wetness=%.9g;adhesion=%.9g;active_depth=%.9g;"
                 "elasticity=%.9g;compaction=%.9g", gs.cell, gs.friction, gs.cohesion, gs.wetness, gs.adhesion, gs.depth,
                 gs.elasticity, gs.compaction);
        break;
    }
    case SIM_NODE_PARTICLES:
    case SIM_NODE_PARTICLE_EMITTER: {
        ParticleSettings ps;
        particle_settings_defaults(&ps);
        particle_settings_params(&ps, list, sizeof list);
        break;
    }
    case SIM_NODE_FORCE_NOISE:
    case SIM_NODE_FORCE_WIND:
    case SIM_NODE_FORCE_VORTEX:
    case SIM_NODE_FORCE_POINT:
    case SIM_NODE_FORCE_DRAG: {
        static const int types[] = { FIELD_TURBULENCE, FIELD_WIND, FIELD_VORTEX, FIELD_FORCE, FIELD_DRAG };
        PhysField f;
        phys_field_defaults(&f, types[n->type - SIM_NODE_FORCE_NOISE]);
        phys_field_params(&f, list, sizeof list);
        break;
    }
    default: break;
    }
    if (list[0]) node_read_params(n, list);
    if (n->type == SIM_NODE_WHITEWATER) { // the node turns the whitewater on
        const NodeDef* d = simnode_def(n->type);
        for (int i = 0; i < 3; i++) n->in[socket_index(d, i == 0 ? "ww_spray" : i == 1 ? "ww_foam" : "ww_bubbles")][0] = 1.0f;
    }
}

// ======================================================================================================================
// The tree
// ======================================================================================================================

NodeTree* simtree_ensure(Scene* s) {
    if (s->sim_tree) return s->sim_tree;
    s->sim_tree = malloc(sizeof *s->sim_tree);
    if (s->sim_tree) nodetree_init(s->sim_tree);
    return s->sim_tree;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

uint64_t simtree_hash(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
    if (!t) return h;
    h = fnv(h, &t->node_count, sizeof t->node_count);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        const NodeDef* d = node_def(n->type);
        h = fnv(h, &n->type, sizeof n->type);
        if (d) h = fnv(h, n->in, sizeof(float) * 4 * (size_t)d->nin);
        h = fnv(h, n->image, strlen(n->image));
    }
    for (int i = 0; i < t->link_count; i++) h = fnv(h, &t->links[i], sizeof t->links[i]);
    return h;
}

static int find_object(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int find_material(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

int simnode_object(const Scene* s, const Node* n) {
    int k = simnode_name_kind(n->type);
    return k == SIMN_OWNED_OBJECT || k == SIMN_OBJECT ? find_object(s, n->image) : -1;
}

// The nodes linked into input `sock` of node `n` (many with SOCKF_MULTI), in link order.
static int inputs_of(const NodeTree* t, int n, const char* sock_name, int* out, int cap) {
    const NodeDef* d = node_def(t->nodes[n].type);
    int sock = d ? socket_index(d, sock_name) : -1;
    int c = 0;
    if (sock < 0) return 0;
    for (int i = 0; i < t->link_count && c < cap; i++)
        if (t->links[i].to == n && t->links[i].to_sock == sock) out[c++] = t->links[i].from;
    return c;
}

int simnode_solver_of(const NodeTree* t, int node) {
    if (node < 0 || node >= t->node_count) return -1;
    if (simnode_solver(t->nodes[node].type) >= 0) return node;
    // downstream (outputs) breadth first
    int queue[NT_MAX_NODES], head = 0, tail = 0;
    bool seen[NT_MAX_NODES] = { 0 };
    queue[tail++] = node;
    seen[node] = true;
    while (head < tail) {
        int c = queue[head++];
        for (int i = 0; i < t->link_count; i++) {
            if (t->links[i].from != c) continue;
            int to = t->links[i].to;
            if (to < 0 || to >= t->node_count || seen[to]) continue;
            if (simnode_solver(t->nodes[to].type) >= 0) return to;
            seen[to] = true;
            queue[tail++] = to;
        }
    }
    // an output node (Material, Export): its Simulation input upstream
    int up[4];
    if (inputs_of(t, node, "Simulation", up, 4) > 0 && simnode_solver(t->nodes[up[0]].type) >= 0) return up[0];
    return -1;
}

int simnode_domain_object(const Scene* s, const NodeTree* t, int solver_node) {
    if (solver_node < 0 || solver_node >= t->node_count) return -1;
    int k = t->nodes[solver_node].type;
    if (k != SIM_NODE_GAS && k != SIM_NODE_LIQUID && k != SIM_NODE_TERRAIN) return -1;
    return simnode_object(s, &t->nodes[solver_node]);
}

// ======================================================================================================================
// Runtime: what the last sync did (per scene)
// ======================================================================================================================

enum { R_SMOKE_EMIT = 1, R_SMOKE_COLLIDE = 2, R_LIQ_FLOW = 4, R_LIQ_EFFECTOR = 8, R_COLLISION = 16, R_PSYS = 32, R_FIELD = 64 };

typedef struct Touched {
    char name[TL_NAME_LEN];
    uint32_t roles;
    char psys[TL_IMAGE_PATH_LEN]; // R_PSYS: the systems' name
} Touched;

typedef struct SimRuntime {
    const Scene* scene;
    uint64_t synced_hash;
    bool synced;
    Touched* touched;
    int touched_count, touched_cap;
    char (*owned)[TL_NAME_LEN];
    int owned_count, owned_cap;
    // per node: its target's object and a hash of the target's settings right after the last sync (simtree_pull)
    uint64_t pulled_hash[NT_MAX_NODES];
    int pulled_obj[NT_MAX_NODES];
} SimRuntime;

#define SIM_RUNTIMES 8
static SimRuntime g_rt[SIM_RUNTIMES];

static void rt_clear(SimRuntime* r) {
    free(r->touched);
    free(r->owned);
    memset(r, 0, sizeof *r);
}

static SimRuntime* rt_get(const Scene* s, bool create) {
    for (int i = 0; i < SIM_RUNTIMES; i++)
        if (g_rt[i].scene == s) return &g_rt[i];
    if (!create) return NULL;
    for (int i = 0; i < SIM_RUNTIMES; i++)
        if (!g_rt[i].scene) {
            g_rt[i].scene = s;
            return &g_rt[i];
        }
    rt_clear(&g_rt[0]); // full: the oldest goes
    g_rt[0].scene = s;
    return &g_rt[0];
}

void simtree_runtime_reset(const Scene* s) {
    SimRuntime* r = rt_get(s, false);
    if (r) rt_clear(r);
}

static Touched* touch_entry(Touched** arr, int* count, int* cap, const char* name, const char* psys) {
    for (int i = 0; i < *count; i++)
        if (strcmp((*arr)[i].name, name) == 0 && strcmp((*arr)[i].psys, psys ? psys : "") == 0) return &(*arr)[i];
    if (*count == *cap) {
        int c = *cap ? *cap * 2 : 32;
        Touched* nt = realloc(*arr, sizeof *nt * (size_t)c);
        if (!nt) return NULL;
        *arr = nt;
        *cap = c;
    }
    Touched* e = &(*arr)[(*count)++];
    memset(e, 0, sizeof *e);
    snprintf(e->name, sizeof e->name, "%s", name);
    snprintf(e->psys, sizeof e->psys, "%s", psys ? psys : "");
    return e;
}

// ======================================================================================================================
// Sync
// ======================================================================================================================

typedef struct Sync {
    Scene* s;
    NodeTree* t;
    vec3 at;
    SimSyncResult* r;
    Touched* now;
    int now_count, now_cap;
    char (*owned)[TL_NAME_LEN];
    int owned_count, owned_cap;
    bool scene_changed;
} Sync;

static void warn(Sync* c, const char* msg, const char* what) {
    if (!c->r || c->r->warning[0]) return;
    snprintf(c->r->warning, sizeof c->r->warning, "%s%s%s", TR(msg), what ? ": " : "", what ? what : "");
}

static void mark(Sync* c, int object, uint32_t role, const char* psys) {
    if (object < 0) return;
    Touched* e = touch_entry(&c->now, &c->now_count, &c->now_cap, c->s->objects[object].name, psys);
    if (e) e->roles |= role;
}

static void own(Sync* c, const char* name) {
    if (c->owned_count == c->owned_cap) {
        int n = c->owned_cap ? c->owned_cap * 2 : 32;
        char(*no)[TL_NAME_LEN] = realloc(c->owned, sizeof *no * (size_t)n);
        if (!no) return;
        c->owned = no;
        c->owned_cap = n;
    }
    snprintf(c->owned[c->owned_count++], TL_NAME_LEN, "%s", name);
}

static void changed(Sync* c) {
    c->scene_changed = true;
    if (c->r) c->r->changed++;
}

static PrimitiveType prim_of(int shape) {
    switch (shape) {
    case SMOKE_SHAPE_BOX: return PRIM_CUBE;
    case SMOKE_SHAPE_CYLINDER: return PRIM_CYLINDER;
    case SMOKE_SHAPE_CONE: return PRIM_CONE;
    case SMOKE_SHAPE_TORUS: return PRIM_TORUS;
    default: return PRIM_UV_SPHERE;
    }
}

static int input_value(const Node* n, const char* name) {
    const NodeDef* d = node_def(n->type);
    int i = d ? socket_index(d, name) : -1;
    return i >= 0 ? (int)lroundf(n->in[i][0]) : 0;
}
static float input_float(const Node* n, const char* name) {
    const NodeDef* d = node_def(n->type);
    int i = d ? socket_index(d, name) : -1;
    return i >= 0 ? n->in[i][0] : 0.0f;
}

// Places a new object of a node: the solvers at the cursor, the others a little around it.
static vec3 place(Sync* c, int type) {
    vec3 p = c->at;
    if (type == SIM_NODE_SHAPE_PRIMITIVE) p.z += 0.5f;
    if (type >= SIM_NODE_FORCE_NOISE && type <= SIM_NODE_FORCE_DRAG) p = v3_add(p, v3(1.5f, 0, 1.0f));
    return p;
}

// Makes the object of a node that makes one (its name in Node.image); -1 without memory.
static int make_object(Sync* c, Node* n) {
    Scene* s = c->s;
    vec3 at = place(c, n->type);
    int o = -1;
    const char* name = NULL;
    switch (n->type) {
    case SIM_NODE_SHAPE_PRIMITIVE: {
        int shape = input_value(n, "_shape");
        o = scene_add_primitive(s, prim_of(shape), at);
        if (o >= 0) {
            Object* ob = &s->objects[o];
            ob->scale = v3(0.25f, 0.25f, 0.25f);
            if (shape == SMOKE_SHAPE_CAPSULE) ob->scale = v3(0.2f, 0.2f, 0.4f);
            ob->display_type = DISPLAY_WIRE;
            ob->hide_render = true;
        }
        n->in[socket_index(node_def(n->type), "_shape")][1] = (float)(shape + 1); // the primitive built
        name = N_("Forma");
        break;
    }
    case SIM_NODE_FORCE_NOISE:
    case SIM_NODE_FORCE_WIND:
    case SIM_NODE_FORCE_VORTEX:
    case SIM_NODE_FORCE_POINT:
    case SIM_NODE_FORCE_DRAG:
        o = scene_add_empty(s, at);
        name = node_def(n->type)->label;
        break;
    case SIM_NODE_GAS: {
        vec3 size = v3(2, 2, 4);
        o = scene_add_volume_object(s, VOL_SOURCE_SIM, NULL, v3_add(at, v3(0, 0, size.z * 0.5f)), size);
        if (o >= 0) {
            VolumeData* v = object_volume(s, &s->objects[o]);
            int m = smoke_material_new(s, SMOKE_KIND_FIRE, v ? v->smoke.fire_color : 0);
            if (m >= 0) object_set_material(&s->objects[o], m);
        }
        name = N_("Gás");
        break;
    }
    case SIM_NODE_LIQUID: {
        o = scene_add_primitive(s, PRIM_CUBE, v3_add(at, v3(0, 0, 1)));
        if (o >= 0) {
            s->objects[o].scale = v3(1, 1, 1); // a 2 m box
            liquid_add(s, o, LIQ_DOMAIN);
            int m = scene_add_material_preset(s, MATPRESET_WATER);
            if (m >= 0) object_set_material(&s->objects[o], m);
        }
        name = N_("Líquido");
        break;
    }
    case SIM_NODE_TERRAIN:
        o = granular_add_terrain_plane(s, at, 6.0f, 150, input_value(n, "material"));
        name = N_("Terreno");
        break;
    default: return -1;
    }
    if (o < 0) {
        warn(c, N_("Memória insuficiente para o objeto"), NULL);
        return -1;
    }
    scene_rename_object(s, o, TR(name));
    snprintf(n->image, sizeof n->image, "%s", s->objects[o].name);
    if (c->r) c->r->created++;
    c->scene_changed = true;
    return o;
}

// A primitive shape whose menu changed: the object gets the new primitive's mesh (same place, name and settings).
static void rebuild_primitive(Sync* c, Node* n, int o) {
    Scene* s = c->s;
    int k = socket_index(node_def(n->type), "_shape");
    int shape = (int)lroundf(n->in[k][0]), built = (int)lroundf(n->in[k][1]) - 1;
    n->in[k][1] = (float)(shape + 1);
    if (built < 0 || prim_of(built) == prim_of(shape) || s->objects[o].type != OBJ_MESH) return; // unknown: as it is
    // a temporary object of the new primitive gives its mesh to ours and goes with the old mesh
    char name[TL_NAME_LEN];
    snprintf(name, sizeof name, "%s", s->objects[o].name);
    int tmp = scene_add_primitive(s, prim_of(shape), s->objects[o].loc);
    if (tmp < 0) return;
    o = find_object(s, name);
    if (o < 0) return;
    int m = s->objects[o].mesh;
    s->objects[o].mesh = s->objects[tmp].mesh;
    s->objects[tmp].mesh = m;
    bool* sel = malloc(sizeof *sel * (size_t)s->object_count);
    if (!sel) return;
    for (int i = 0; i < s->object_count; i++) {
        sel[i] = s->objects[i].selected;
        s->objects[i].selected = i == tmp;
    }
    int count = s->object_count;
    int freed[4];
    int nf = scene_delete_selected(s, freed, 4);
    for (int i = 0; i < nf && c->r && c->r->freed_count < 64; i++) c->r->freed[c->r->freed_count++] = freed[i];
    for (int i = 0, j = 0; i < count; i++) // the selection of the others back (the temporary one is gone)
        if (i != tmp && j < s->object_count) s->objects[j++].selected = sel[i];
    free(sel);
    c->scene_changed = true;
}

// --- writing settings, only what changed ----------------------------------------------------------------------------

static void write_smoke_domain(Sync* c, int o, const char* list) {
    VolumeData* v = object_volume(c->s, &c->s->objects[o]);
    if (!v || v->source != VOL_SOURCE_SIM) return;
    SmokeDomain tmp = v->smoke;
    smoke_domain_set_params(&tmp, list);
    if (memcmp(&tmp, &v->smoke, sizeof tmp) != 0) {
        v->smoke = tmp;
        v->revision++;
        changed(c);
    }
}

static void write_smoke_object(Sync* c, int o, const char* list, bool emit, bool collide, int shape) {
    Object* ob = &c->s->objects[o];
    SmokeObject tmp = ob->smoke;
    if (emit && !tmp.emit) {
        bool col = tmp.collide;
        float fr = tmp.collider_friction;
        smoke_object_defaults(&tmp);
        tmp.collide = col;
        tmp.collider_friction = fr;
    }
    if (list) smoke_object_set_params(&tmp, list);
    if (emit) {
        tmp.emit = true;
        tmp.shape = (uint8_t)shape;
    }
    if (collide) tmp.collide = true;
    if (memcmp(&tmp, &ob->smoke, sizeof tmp) != 0) {
        ob->smoke = tmp;
        changed(c);
    }
}

static int smoke_shape_of(const Sync* c, const Node* shape_node, int o) {
    if (shape_node->type == SIM_NODE_SHAPE_PRIMITIVE) return input_value(shape_node, "_shape");
    if (shape_node->type == SIM_NODE_SHAPE_PARTICLES) return SMOKE_SHAPE_PARTICLES;
    return c->s->objects[o].type == OBJ_CURVE ? SMOKE_SHAPE_CURVE : SMOKE_SHAPE_MESH;
}

// The object's Liquid modifier of a role (added when missing); its settings after the list, written when they differ.
static void write_liquid(Sync* c, int o, int role, const char* list, int domain) {
    Scene* s = c->s;
    int cur = liquid_modifier_of(s, o);
    if (cur >= 0 && s->mods.items[cur].liquid.role != role) {
        if (s->mods.items[cur].liquid.role == LIQ_DOMAIN) {
            warn(c, N_("Um domínio de líquido não pode ser emissor nem colisor"), s->objects[o].name);
            return;
        }
        liquid_remove(s, o);
        cur = -1;
    }
    int m = cur >= 0 ? cur : liquid_add(s, o, role);
    if (m < 0) return;
    if (cur < 0) c->scene_changed = true;
    LiquidSettings tmp = s->mods.items[m].liquid;
    if (list) {
        char item[400];
        for (const char* p = list; p && *p;) {
            const char* e = strchr(p, ';');
            size_t len = e ? (size_t)(e - p) : strlen(p);
            if (len >= sizeof item) len = sizeof item - 1;
            memcpy(item, p, len);
            item[len] = 0;
            char* eq = strchr(item, '=');
            if (eq) {
                *eq = 0;
                liquid_set_param(&tmp, item, eq + 1);
            }
            p = e ? e + 1 : NULL;
        }
    }
    if (memcmp(&tmp, &s->mods.items[m].liquid, sizeof tmp) != 0) {
        s->mods.items[m].liquid = tmp;
        s->mods.revision++;
        liquid_touch(s, domain >= 0 ? domain : o);
        changed(c);
    }
}

static void write_collision(Sync* c, int o, float friction, float thickness) {
    Object* ob = &c->s->objects[o];
    PhysCollision tmp = ob->collision;
    if (!tmp.use) phys_collision_defaults(&tmp);
    tmp.use = true;
    tmp.friction = friction;
    if (thickness > 0.0f) tmp.thickness_outer = thickness;
    if (memcmp(&tmp, &ob->collision, sizeof tmp) != 0) {
        ob->collision = tmp;
        changed(c);
    }
}

static int field_type_of(int node_type) {
    static const int types[] = { FIELD_TURBULENCE, FIELD_WIND, FIELD_VORTEX, FIELD_FORCE, FIELD_DRAG };
    return node_type >= SIM_NODE_FORCE_NOISE && node_type <= SIM_NODE_FORCE_DRAG ? types[node_type - SIM_NODE_FORCE_NOISE] : FIELD_NONE;
}

static void write_field(Sync* c, int o, const Node* n, bool on) {
    Object* ob = &c->s->objects[o];
    int type = field_type_of(n->type);
    PhysField tmp = ob->field;
    if (on) {
        if (tmp.type != type) phys_field_defaults(&tmp, type);
        char list[1024] = "";
        node_params(n, list, sizeof list);
        phys_field_set_params(&tmp, list);
        tmp.type = (uint8_t)type;
    } else {
        tmp.type = FIELD_NONE; // unlinked: the empty stays, it pushes nothing
    }
    if (memcmp(&tmp, &ob->field, sizeof tmp) != 0) {
        ob->field = tmp;
        changed(c);
    }
}

static void write_granular(Sync* c, int o, Node* n) {
    Scene* s = c->s;
    int m = mods_find(s, o, MOD_GRANULAR_TERRAIN);
    if (m < 0) {
        m = granular_add_terrain(s, o, input_value(n, "material"));
        if (m < 0) return;
        c->scene_changed = true;
    }
    Modifier tmp = s->mods.items[m];
    int mat = input_value(n, "material");
    if (mat != tmp.granular.material) { // a new material: its defaults, shown on the node too
        GranularSettings gs;
        granular_settings_defaults(&gs, mat);
        gs.uid = tmp.granular.uid;
        gs.mode = tmp.granular.mode;
        gs.frame_start = tmp.granular.frame_start;
        gs.frame_end = tmp.granular.frame_end;
        tmp.granular = gs;
        char list[2048] = "";
        modifier_params(&tmp, list, sizeof list);
        node_read_params(n, list);
    }
    char list[2048] = "";
    node_params(n, list, sizeof list);
    modifier_set_params(&tmp, list);
    if (memcmp(&tmp.granular, &s->mods.items[m].granular, sizeof tmp.granular) != 0) {
        s->mods.items[m].granular = tmp.granular;
        s->mods.revision++;
        changed(c);
    }
}

// The particle systems a Particle emitter keeps on a mesh: found by name, made when missing.
static void write_particles(Sync* c, int o, const Node* emitter, const Node* solver) {
    Scene* s = c->s;
    if (s->objects[o].type != OBJ_MESH) {
        warn(c, N_("Partículas só saem de malhas"), s->objects[o].name);
        return;
    }
    int sys = -1;
    for (int i = 0; i < s->particles.count; i++)
        if (s->particles.systems[i].object == o && strcmp(s->particles.systems[i].name, emitter->image) == 0) sys = i;
    if (sys < 0) {
        sys = particles_add_system(s, o);
        if (sys < 0) return;
        snprintf(s->particles.systems[sys].name, sizeof s->particles.systems[sys].name, "%s", emitter->image);
        c->scene_changed = true;
    }
    int si = s->particles.systems[sys].settings;
    if (si < 0) return;
    char list[4096] = "";
    node_params(emitter, list, sizeof list);
    node_params(solver, list, sizeof list);
    ParticleSettings tmp = s->particles.settings[si];
    particle_settings_set_params(&tmp, list);
    if (memcmp(&tmp, &s->particles.settings[si], sizeof tmp) != 0) {
        s->particles.settings[si] = tmp;
        particles_settings_touch(s, si);
        changed(c);
    }
}

static void remember_pull(SimRuntime* rt, int node, int object, uint64_t hash) {
    if (!rt || node < 0 || node >= NT_MAX_NODES) return;
    rt->pulled_hash[node] = hash;
    rt->pulled_obj[node] = object;
}

// The target of a node now (what simtree_pull compares): its object, a hash of the settings' bytes and, when out is
// given, the settings as a list ("" when none). The hash alone is cheap: the list is made only when it changed.
static void target_list(const Scene* s, const NodeTree* t, int node, int* object, uint64_t* bytes_hash, char* out, int cap) {
    if (out) out[0] = 0;
    *object = -1;
    *bytes_hash = 0;
    const Node* n = &t->nodes[node];
    int o = -1, sv, kind = 0; // 1 smoke domain, 2 liquid, 3 modifier, 4 field, 5 smoke object
    const void* p = NULL;
    size_t size = 0;
    switch (n->type) {
    case SIM_NODE_GAS:
    case SIM_NODE_COMBUSTION:
    case SIM_NODE_DISSIPATION:
    case SIM_NODE_TURBULENCE:
        sv = simnode_solver_of(t, node);
        o = sv >= 0 && t->nodes[sv].type == SIM_NODE_GAS ? simnode_object(s, &t->nodes[sv]) : -1;
        if (o >= 0) {
            VolumeData* v = object_volume((Scene*)s, &s->objects[o]);
            if (v) p = &v->smoke, size = sizeof v->smoke, kind = 1;
        }
        break;
    case SIM_NODE_LIQUID:
    case SIM_NODE_WHITEWATER:
    case SIM_NODE_LIQUID_SURFACE:
        sv = simnode_solver_of(t, node);
        o = sv >= 0 && t->nodes[sv].type == SIM_NODE_LIQUID ? simnode_object(s, &t->nodes[sv]) : -1;
        if (o >= 0) {
            int m = liquid_modifier_of(s, o);
            if (m >= 0) p = &s->mods.items[m].liquid, size = sizeof(LiquidSettings), kind = 2;
        }
        break;
    case SIM_NODE_TERRAIN:
        o = simnode_object(s, n);
        if (o >= 0) {
            int m = mods_find(s, o, MOD_GRANULAR_TERRAIN);
            if (m >= 0) p = &s->mods.items[m], size = sizeof(Modifier), kind = 3;
        }
        break;
    case SIM_NODE_FORCE_NOISE:
    case SIM_NODE_FORCE_WIND:
    case SIM_NODE_FORCE_VORTEX:
    case SIM_NODE_FORCE_POINT:
    case SIM_NODE_FORCE_DRAG:
        o = simnode_object(s, n);
        if (o >= 0 && s->objects[o].field.type == field_type_of(n->type)) p = &s->objects[o].field, size = sizeof(PhysField), kind = 4;
        break;
    case SIM_NODE_GAS_EMITTER:
    case SIM_NODE_LIQUID_EMITTER:
    case SIM_NODE_LIQUID_DRAIN: { // the first shape's object
        int sh[1];
        if (inputs_of(t, node, "Shapes", sh, 1) == 1) o = simnode_object(s, &t->nodes[sh[0]]);
        if (o < 0) break;
        if (n->type == SIM_NODE_GAS_EMITTER) {
            if (s->objects[o].smoke.emit) p = &s->objects[o].smoke, size = sizeof(SmokeObject), kind = 5;
        } else {
            int m = liquid_modifier_of(s, o);
            if (m >= 0 && s->mods.items[m].liquid.role == LIQ_FLOW) p = &s->mods.items[m].liquid, size = sizeof(LiquidSettings), kind = 2;
        }
        break;
    }
    default: break;
    }
    if (!p) return;
    *object = o;
    *bytes_hash = fnv(1469598103934665603ull, p, size);
    if (!out) return;
    switch (kind) {
    case 1: smoke_domain_params(p, out, cap); break;
    case 2: liquid_params(p, out, cap); break;
    case 3: modifier_params(p, out, cap); break;
    case 4: phys_field_params(p, out, cap); break;
    case 5: smoke_object_params(p, out, cap); break;
    }
}

// The objects of the shapes linked into a node's Shapes input.
static int shape_objects(Sync* c, int node, int* objs, int* shapes, int cap) {
    int sh[NT_MAX_NODES];
    int ns = inputs_of(c->t, node, "Shapes", sh, NT_MAX_NODES), k = 0;
    for (int i = 0; i < ns && k < cap; i++) {
        int o = simnode_object(c->s, &c->t->nodes[sh[i]]);
        if (o < 0) continue;
        objs[k] = o;
        shapes[k] = sh[i];
        k++;
    }
    return k;
}

static void sync_forces(Sync* c, int solver, bool* force_on) {
    int f[NT_MAX_NODES];
    int nf = inputs_of(c->t, solver, "Forces", f, NT_MAX_NODES);
    for (int i = 0; i < nf; i++) force_on[f[i]] = true;
}

static void sync_colliders(Sync* c, int solver, int domain) {
    int col[NT_MAX_NODES];
    int nc = inputs_of(c->t, solver, "Colliders", col, NT_MAX_NODES);
    int kind = c->t->nodes[solver].type;
    for (int i = 0; i < nc; i++) {
        const Node* cn = &c->t->nodes[col[i]];
        int objs[NT_MAX_NODES], shapes[NT_MAX_NODES];
        int no = shape_objects(c, col[i], objs, shapes, NT_MAX_NODES);
        float fr = input_float(cn, "_friction"), th = input_float(cn, "_thickness");
        for (int k = 0; k < no; k++) {
            int o = objs[k];
            if (o == domain) continue;
            if (kind == SIM_NODE_GAS) {
                char list[128];
                snprintf(list, sizeof list, "collider_friction=%.9g", fr);
                write_smoke_object(c, o, list, false, true, 0);
                mark(c, o, R_SMOKE_COLLIDE, NULL);
            } else if (kind == SIM_NODE_LIQUID) {
                char list[512];
                snprintf(list, sizeof list, "effector_use=1;effector_friction=%.9g;surface_thickness=%.9g;effector_adhesion=%.9g;"
                         "effector_buoyancy=%d;effector_invert=%d;effector_planar=%d", fr, th, input_float(cn, "_adhesion"),
                         input_value(cn, "_buoyancy"), input_value(cn, "_invert"), input_value(cn, "_planar"));
                write_liquid(c, o, LIQ_EFFECTOR, list, domain);
                mark(c, o, R_LIQ_EFFECTOR, NULL);
            } else {
                write_collision(c, o, fr, th);
                mark(c, o, R_COLLISION, NULL);
            }
        }
    }
}

// The modifiers of a solver into its list (only the linked ones: the others stay as the Properties have them).
static void modifier_params_of(Sync* c, int solver, int mod_kind_node_lo, int mod_kind_node_hi, char* list, int cap) {
    int m[NT_MAX_NODES];
    int nm = inputs_of(c->t, solver, "Modifiers", m, NT_MAX_NODES);
    for (int i = 0; i < nm; i++) {
        const Node* mn = &c->t->nodes[m[i]];
        if (mn->type >= mod_kind_node_lo && mn->type <= mod_kind_node_hi) node_params(mn, list, cap);
    }
}

static void sync_gas(Sync* c, int sv) {
    Node* n = &c->t->nodes[sv];
    int dom = simnode_object(c->s, n);
    if (dom < 0) return;
    if (c->s->objects[dom].type != OBJ_VOLUME) {
        warn(c, N_("O objeto da simulação de gás não é um volume"), n->image);
        return;
    }
    char list[8192] = "";
    node_params(n, list, sizeof list);
    modifier_params_of(c, sv, SIM_NODE_COMBUSTION, SIM_NODE_TURBULENCE, list, sizeof list);
    write_smoke_domain(c, dom, list);
    int em[NT_MAX_NODES];
    int ne = inputs_of(c->t, sv, "Emitters", em, NT_MAX_NODES);
    for (int i = 0; i < ne; i++) {
        const Node* en = &c->t->nodes[em[i]];
        char el[4096] = "";
        node_params(en, el, sizeof el);
        int objs[NT_MAX_NODES], shapes[NT_MAX_NODES];
        int no = shape_objects(c, em[i], objs, shapes, NT_MAX_NODES);
        for (int k = 0; k < no; k++) {
            if (objs[k] == dom) continue;
            const Node* sn = &c->t->nodes[shapes[k]];
            char l2[4400];
            snprintf(l2, sizeof l2, "%s", el);
            if (sn->type == SIM_NODE_SHAPE_PARTICLES) node_params(sn, l2, sizeof l2);
            write_smoke_object(c, objs[k], l2, true, false, smoke_shape_of(c, sn, objs[k]));
            mark(c, objs[k], R_SMOKE_EMIT, NULL);
        }
    }
    sync_colliders(c, sv, dom);
}

static void sync_liquid(Sync* c, int sv) {
    Node* n = &c->t->nodes[sv];
    int dom = simnode_object(c->s, n);
    if (dom < 0) return;
    if (c->s->objects[dom].type != OBJ_MESH) {
        warn(c, N_("O objeto da simulação de líquido não é uma malha"), n->image);
        return;
    }
    char list[8192] = "";
    node_params(n, list, sizeof list);
    modifier_params_of(c, sv, SIM_NODE_WHITEWATER, SIM_NODE_LIQUID_SURFACE, list, sizeof list);
    write_liquid(c, dom, LIQ_DOMAIN, list, dom);
    int em[NT_MAX_NODES];
    int ne = inputs_of(c->t, sv, "Emitters", em, NT_MAX_NODES);
    for (int i = 0; i < ne; i++) {
        const Node* en = &c->t->nodes[em[i]];
        char el[4096] = "flow_use=1";
        node_params(en, el, sizeof el);
        if (en->type == SIM_NODE_LIQUID_DRAIN) strncat(el, ";flow_behavior=1", sizeof el - strlen(el) - 1);
        int objs[NT_MAX_NODES], shapes[NT_MAX_NODES];
        int no = shape_objects(c, em[i], objs, shapes, NT_MAX_NODES);
        for (int k = 0; k < no; k++) {
            if (objs[k] == dom) continue;
            if (c->s->objects[objs[k]].type != OBJ_MESH) {
                warn(c, N_("O líquido só sai de malhas"), c->s->objects[objs[k]].name);
                continue;
            }
            write_liquid(c, objs[k], LIQ_FLOW, el, dom);
            mark(c, objs[k], R_LIQ_FLOW, NULL);
        }
    }
    sync_colliders(c, sv, dom);
}

static void sync_terrain(Sync* c, int sv) {
    Node* n = &c->t->nodes[sv];
    int dom = simnode_object(c->s, n);
    if (dom < 0) return;
    if (c->s->objects[dom].type != OBJ_MESH) {
        warn(c, N_("O objeto do terreno não é uma malha"), n->image);
        return;
    }
    write_granular(c, dom, n);
    sync_colliders(c, sv, dom);
}

static void sync_particles(Sync* c, int sv) {
    const Node* n = &c->t->nodes[sv];
    int em[NT_MAX_NODES];
    int ne = inputs_of(c->t, sv, "Emitters", em, NT_MAX_NODES);
    for (int i = 0; i < ne; i++) {
        Node* en = &c->t->nodes[em[i]];
        int objs[NT_MAX_NODES], shapes[NT_MAX_NODES];
        int no = shape_objects(c, em[i], objs, shapes, NT_MAX_NODES);
        for (int k = 0; k < no; k++) {
            write_particles(c, objs[k], en, n);
            mark(c, objs[k], R_PSYS, en->image);
        }
    }
    sync_colliders(c, sv, -1);
}

static void sync_material(Sync* c, int node) {
    Node* n = &c->t->nodes[node];
    int sv = simnode_solver_of(c->t, node);
    int dom = simnode_domain_object(c->s, c->t, sv);
    if (dom < 0) return;
    Object* ob = &c->s->objects[dom];
    if (!n->image[0] || find_material(c->s, n->image) < 0) { // none chosen yet (or renamed): the one the domain has
        int cur = object_material(ob, 0);
        if (cur >= 0) snprintf(n->image, sizeof n->image, "%s", c->s->materials[cur].name);
        return;
    }
    int m = find_material(c->s, n->image);
    if (m < 0) return;
    if (object_material(ob, 0) != m) {
        object_set_material(ob, m);
        changed(c);
    }
}

// Unique names for the particle emitters' systems ("Partículas", "Partículas.001"...).
static void name_particle_emitters(NodeTree* t) {
    for (int i = 0; i < t->node_count; i++) {
        Node* n = &t->nodes[i];
        if (n->type != SIM_NODE_PARTICLE_EMITTER) continue;
        bool dup = !n->image[0];
        for (int j = 0; j < i && !dup; j++)
            if (t->nodes[j].type == SIM_NODE_PARTICLE_EMITTER && strcmp(t->nodes[j].image, n->image) == 0) dup = true;
        if (!dup) continue;
        for (int k = 0; k < 10000; k++) {
            char name[64];
            if (k == 0) snprintf(name, sizeof name, "%s", TR("Partículas"));
            else snprintf(name, sizeof name, "%s.%03d", TR("Partículas"), k);
            bool used = false;
            for (int j = 0; j < t->node_count && !used; j++)
                if (j != i && t->nodes[j].type == SIM_NODE_PARTICLE_EMITTER && strcmp(t->nodes[j].image, name) == 0) used = true;
            if (!used) {
                snprintf(n->image, sizeof n->image, "%s", name);
                break;
            }
        }
    }
}

// What an object lost (a role the last sync gave and this one didn't).
static void unset_roles(Sync* c, int o, uint32_t roles, const char* psys) {
    Scene* s = c->s;
    Object* ob = &s->objects[o];
    if (roles & R_SMOKE_EMIT && ob->smoke.emit) {
        ob->smoke.emit = false;
        changed(c);
    }
    if (roles & R_SMOKE_COLLIDE && ob->smoke.collide) {
        ob->smoke.collide = false;
        changed(c);
    }
    if (roles & (R_LIQ_FLOW | R_LIQ_EFFECTOR)) {
        int m = liquid_modifier_of(s, o);
        if (m >= 0 && s->mods.items[m].liquid.role != LIQ_DOMAIN) {
            liquid_remove(s, o);
            liquid_touch(s, -1);
            changed(c);
        }
    }
    if (roles & R_COLLISION && ob->collision.use) {
        ob->collision.use = false;
        changed(c);
    }
    if (roles & R_PSYS)
        for (int i = s->particles.count - 1; i >= 0; i--)
            if (s->particles.systems[i].object == o && strcmp(s->particles.systems[i].name, psys) == 0) {
                particles_remove_system(s, i);
                changed(c);
            }
}

bool simtree_needs_sync(const Scene* s, const NodeTree* t) {
    SimRuntime* r = rt_get(s, false);
    if (!t) return r && (r->touched_count || r->owned_count);
    return !r || !r->synced || r->synced_hash != simtree_hash(t);
}

bool simtree_sync(Scene* s, NodeTree* t, vec3 at, SimSyncResult* r) {
    if (r) memset(r, 0, sizeof *r);
    SimRuntime* rt = rt_get(s, true);
    Sync c = { s, t, at, r, NULL, 0, 0, NULL, 0, 0, false };
    if (t) {
        name_particle_emitters(t);
        // 1. the objects the nodes make
        for (int i = 0; i < t->node_count; i++) {
            Node* n = &t->nodes[i];
            if (simnode_name_kind(n->type) != SIMN_OWNED_OBJECT) continue;
            int o = simnode_object(s, n);
            if (o < 0 && !n->image[0]) o = make_object(&c, n);
            if (o < 0) {
                if (n->image[0]) warn(&c, N_("O objeto do node foi apagado"), n->image);
                continue;
            }
            if (n->type == SIM_NODE_SHAPE_PRIMITIVE) {
                rebuild_primitive(&c, n, o);
                o = simnode_object(s, n);
            }
            if (o >= 0) own(&c, s->objects[o].name);
        }
        // 2. the solvers and what feeds them
        bool force_on[NT_MAX_NODES] = { 0 };
        for (int i = 0; i < t->node_count; i++) {
            switch (t->nodes[i].type) {
            case SIM_NODE_GAS: sync_gas(&c, i); break;
            case SIM_NODE_LIQUID: sync_liquid(&c, i); break;
            case SIM_NODE_TERRAIN: sync_terrain(&c, i); break;
            case SIM_NODE_PARTICLES: sync_particles(&c, i); break;
            default: continue;
            }
            sync_forces(&c, i, force_on);
        }
        // 3. forces (on while a solver uses them), materials
        for (int i = 0; i < t->node_count; i++) {
            const Node* n = &t->nodes[i];
            if (field_type_of(n->type) != FIELD_NONE) {
                int o = simnode_object(s, n);
                if (o >= 0) {
                    write_field(&c, o, n, force_on[i]);
                    mark(&c, o, R_FIELD, NULL);
                }
            } else if (n->type == SIM_NODE_MATERIAL) {
                sync_material(&c, i);
            }
        }
    }
    // 4. roles no node gives any more
    if (rt) {
        for (int i = 0; i < rt->touched_count; i++) {
            const Touched* e = &rt->touched[i];
            int o = find_object(s, e->name);
            if (o < 0) continue;
            uint32_t now = 0;
            for (int k = 0; k < c.now_count; k++)
                if (strcmp(c.now[k].name, e->name) == 0 && strcmp(c.now[k].psys, e->psys) == 0) now = c.now[k].roles;
            uint32_t lost = e->roles & ~now;
            if (lost) unset_roles(&c, o, lost, e->psys);
        }
        // 5. objects whose node was deleted
        bool any = false;
        bool* sel = malloc(sizeof *sel * (size_t)(s->object_count ? s->object_count : 1));
        if (sel) {
            for (int i = 0; i < s->object_count; i++) sel[i] = s->objects[i].selected;
            for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
            for (int i = 0; i < rt->owned_count; i++) {
                bool still = false;
                for (int k = 0; k < c.owned_count && !still; k++) still = strcmp(c.owned[k], rt->owned[i]) == 0;
                int o = still ? -1 : find_object(s, rt->owned[i]);
                if (o < 0) continue;
                s->objects[o].selected = true;
                sel[o] = false;
                any = true;
            }
            if (any) {
                char keep_names[64][TL_NAME_LEN];
                int nk = 0;
                for (int i = 0; i < s->object_count && nk < 64; i++)
                    if (sel[i]) snprintf(keep_names[nk++], TL_NAME_LEN, "%s", s->objects[i].name);
                int before = s->object_count;
                int freed[64];
                int nf = scene_delete_selected(s, freed, 64);
                for (int i = 0; i < nf && r && r->freed_count < 64; i++) r->freed[r->freed_count++] = freed[i];
                if (r) r->removed += before - s->object_count;
                for (int i = 0; i < nk; i++) {
                    int o = find_object(s, keep_names[i]);
                    if (o >= 0) s->objects[o].selected = true;
                }
                c.scene_changed = true;
            } else {
                for (int i = 0; i < s->object_count; i++) s->objects[i].selected = sel[i];
            }
            free(sel);
        }
        // the runtime keeps this sync's
        free(rt->touched);
        rt->touched = c.now;
        rt->touched_count = c.now_count;
        rt->touched_cap = c.now_cap;
        c.now = NULL;
        free(rt->owned);
        rt->owned = c.owned;
        rt->owned_count = c.owned_count;
        rt->owned_cap = c.owned_cap;
        c.owned = NULL;
        rt->synced = true;
        rt->synced_hash = simtree_hash(t);
        for (int i = 0; i < NT_MAX_NODES; i++) remember_pull(rt, i, -1, 0);
        if (t)
            for (int i = 0; i < t->node_count && i < NT_MAX_NODES; i++) {
                int o;
                uint64_t h;
                target_list(s, t, i, &o, &h, NULL, 0);
                remember_pull(rt, i, o, h);
            }
    }
    free(c.now);
    free(c.owned);
    if (c.scene_changed) {
        scene_update_world(s);
    }
    return c.scene_changed;
}

bool simtree_pull(Scene* s, NodeTree* t) {
    SimRuntime* rt = rt_get(s, false);
    if (!rt || !t || !rt->synced) return false;
    bool any = false;
    for (int i = 0; i < t->node_count && i < NT_MAX_NODES; i++) {
        if (rt->pulled_obj[i] < 0) continue;
        int o;
        uint64_t h;
        target_list(s, t, i, &o, &h, NULL, 0); // the bytes' hash only: the list is made when they changed
        if (o < 0 || o != rt->pulled_obj[i] || h == rt->pulled_hash[i]) continue;
        // the node wrote these settings at the last sync: what differs from it now came from the Properties
        char list[8192];
        target_list(s, t, i, &o, &h, list, sizeof list);
        if (node_read_params(&t->nodes[i], list)) any = true;
        remember_pull(rt, i, o, h);
    }
    return any;
}

void simtree_object_renamed(Scene* s, const char* old_name, const char* new_name) {
    if (!old_name || !new_name || strcmp(old_name, new_name) == 0) return;
    NodeTree* t = s->sim_tree;
    uint64_t before = simtree_hash(t);
    if (t)
        for (int i = 0; i < t->node_count; i++) {
            int k = simnode_name_kind(t->nodes[i].type);
            if ((k == SIMN_OWNED_OBJECT || k == SIMN_OBJECT) && strcmp(t->nodes[i].image, old_name) == 0)
                snprintf(t->nodes[i].image, sizeof t->nodes[i].image, "%s", new_name);
        }
    SimRuntime* rt = rt_get(s, false);
    if (!rt) return;
    for (int i = 0; i < rt->touched_count; i++)
        if (strcmp(rt->touched[i].name, old_name) == 0) snprintf(rt->touched[i].name, TL_NAME_LEN, "%s", new_name);
    for (int i = 0; i < rt->owned_count; i++)
        if (strcmp(rt->owned[i], old_name) == 0) snprintf(rt->owned[i], TL_NAME_LEN, "%s", new_name);
    if (t && rt->synced && rt->synced_hash == before) rt->synced_hash = simtree_hash(t); // only names moved: nothing to write
}

void simtree_material_renamed(Scene* s, const char* old_name, const char* new_name) {
    NodeTree* t = s->sim_tree;
    if (!t || !old_name || !new_name) return;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == SIM_NODE_MATERIAL && strcmp(t->nodes[i].image, old_name) == 0)
            snprintf(t->nodes[i].image, sizeof t->nodes[i].image, "%s", new_name);
}

// ======================================================================================================================
// Trees from the scene
// ======================================================================================================================

typedef struct Adopt {
    Scene* s;
    NodeTree* t;
    float x, y;
    int added;
    float col_y[6]; // next free y per column
} Adopt;

static int add_node(Adopt* a, int type, int column) {
    static const float col_x[6] = { 0, 220, 470, 720, 980, 1220 };
    int n = nodetree_add_node(a->t, type, a->x + col_x[column], a->col_y[column]);
    if (n < 0) return -1;
    float h = 60.0f + 26.0f * (float)node_def(type)->nin;
    a->col_y[column] += fminf(h, 420.0f) + 30.0f;
    a->added++;
    return n;
}

static bool already_kept(const NodeTree* t, const char* name) {
    for (int i = 0; i < t->node_count; i++) {
        int k = simnode_name_kind(t->nodes[i].type);
        if ((k == SIMN_OWNED_OBJECT || k == SIMN_OBJECT) && strcmp(t->nodes[i].image, name) == 0) return true;
    }
    return false;
}

// A shape node for an object (a primitive the node keeps when it is one the gas solver knows, else Object).
static int shape_node(Adopt* a, int o, int smoke_shape) {
    Scene* s = a->s;
    for (int i = 0; i < a->t->node_count; i++) { // one shape node per object
        int ty = a->t->nodes[i].type;
        if ((ty == SIM_NODE_SHAPE_PRIMITIVE || ty == SIM_NODE_SHAPE_OBJECT || ty == SIM_NODE_SHAPE_PARTICLES) &&
            strcmp(a->t->nodes[i].image, s->objects[o].name) == 0)
            return i;
    }
    bool prim = smoke_shape >= SMOKE_SHAPE_SPHERE && smoke_shape <= SMOKE_SHAPE_CAPSULE;
    int type = smoke_shape == SMOKE_SHAPE_PARTICLES ? SIM_NODE_SHAPE_PARTICLES : prim ? SIM_NODE_SHAPE_PRIMITIVE : SIM_NODE_SHAPE_OBJECT;
    int n = add_node(a, type, 0);
    if (n < 0) return -1;
    Node* nd = &a->t->nodes[n];
    snprintf(nd->image, sizeof nd->image, "%s", s->objects[o].name);
    if (prim) {
        int k = socket_index(node_def(type), "_shape");
        nd->in[k][0] = (float)smoke_shape;
        nd->in[k][1] = (float)(smoke_shape + 1);
    }
    if (type == SIM_NODE_SHAPE_PARTICLES) nd->in[0][0] = s->objects[o].smoke.particle_radius;
    return n;
}

static int link_named(NodeTree* t, int from, int to, const char* sock) {
    const NodeDef* d = node_def(t->nodes[to].type);
    int i = d ? socket_index(d, sock) : -1;
    return i >= 0 && nodetree_link(t, from, 0, to, i);
}

static int adopt_solver(Adopt* a, int dom, int type) {
    Scene* s = a->s;
    int n = add_node(a, type, 3);
    if (n < 0) return -1;
    Node* nd = &a->t->nodes[n];
    snprintf(nd->image, sizeof nd->image, "%s", s->objects[dom].name);
    char list[8192] = "";
    if (type == SIM_NODE_GAS) {
        VolumeData* v = object_volume(s, &s->objects[dom]);
        if (v) smoke_domain_params(&v->smoke, list, sizeof list);
    } else if (type == SIM_NODE_LIQUID) {
        int m = liquid_modifier_of(s, dom);
        if (m >= 0) liquid_params(&s->mods.items[m].liquid, list, sizeof list);
    } else {
        int m = mods_find(s, dom, MOD_GRANULAR_TERRAIN);
        if (m >= 0) modifier_params(&s->mods.items[m], list, sizeof list);
    }
    node_read_params(nd, list);
    // the gas modifiers carry the domain's combustion / dissipation / turbulence (as the domain has them)
    if (type == SIM_NODE_GAS)
        for (int k = SIM_NODE_COMBUSTION; k <= SIM_NODE_TURBULENCE; k++) {
            int m = add_node(a, k, 2);
            if (m < 0) continue;
            node_read_params(&a->t->nodes[m], list);
            link_named(a->t, m, n, "Modifiers");
        }
    if (type == SIM_NODE_LIQUID) {
        int m = liquid_modifier_of(s, dom);
        if (m >= 0 && (s->mods.items[m].liquid.ww_spray || s->mods.items[m].liquid.ww_foam || s->mods.items[m].liquid.ww_bubbles)) {
            int w = add_node(a, SIM_NODE_WHITEWATER, 2);
            if (w >= 0) {
                node_read_params(&a->t->nodes[w], list);
                link_named(a->t, w, n, "Modifiers");
            }
        }
    }
    // its material
    int mat = object_material(&s->objects[dom], 0);
    if (mat >= 0 && type != SIM_NODE_TERRAIN) {
        int mn = add_node(a, SIM_NODE_MATERIAL, 4);
        if (mn >= 0) {
            snprintf(a->t->nodes[mn].image, sizeof a->t->nodes[mn].image, "%s", s->materials[mat].name);
            link_named(a->t, n, mn, "Simulation");
        }
    }
    return n;
}

int simtree_adopt(Scene* s, NodeTree* t, const int* objects, int count, float x, float y) {
    if (!s || !t) return 0;
    Adopt a = { s, t, x, y, 0, { y, y, y, y, y, y } };
    int gas = -1, liq = -1, ter = -1;
    // the domains first (the others link to them)
    for (int i = 0; i < count; i++) {
        int o = objects[i];
        if (o < 0 || o >= s->object_count || already_kept(t, s->objects[o].name)) continue;
        Object* ob = &s->objects[o];
        VolumeData* v = ob->type == OBJ_VOLUME ? object_volume(s, ob) : NULL;
        if (v && v->source == VOL_SOURCE_SIM) {
            int n = adopt_solver(&a, o, SIM_NODE_GAS);
            if (gas < 0) gas = n;
        } else if (liquid_is_domain(s, o)) {
            int n = adopt_solver(&a, o, SIM_NODE_LIQUID);
            if (liq < 0) liq = n;
        } else if (granular_terrain_settings(s, o)) {
            int n = adopt_solver(&a, o, SIM_NODE_TERRAIN);
            if (ter < 0) ter = n;
        }
    }
    int any_solver = gas >= 0 ? gas : liq >= 0 ? liq : ter;
    for (int i = 0; i < count; i++) {
        int o = objects[i];
        if (o < 0 || o >= s->object_count || already_kept(t, s->objects[o].name)) continue;
        Object* ob = &s->objects[o];
        char list[4096] = "";
        if (ob->smoke.emit && gas >= 0) {
            int sh = shape_node(&a, o, ob->smoke.shape);
            int en = add_node(&a, SIM_NODE_GAS_EMITTER, 1);
            if (en >= 0 && sh >= 0) {
                smoke_object_params(&ob->smoke, list, sizeof list);
                node_read_params(&t->nodes[en], list);
                link_named(t, sh, en, "Shapes");
                link_named(t, en, gas, "Emitters");
            }
        }
        if (ob->smoke.collide && gas >= 0) {
            int sh = shape_node(&a, o, SMOKE_SHAPE_MESH);
            int cn = add_node(&a, SIM_NODE_COLLIDER, 1);
            if (cn >= 0 && sh >= 0) {
                t->nodes[cn].in[socket_index(node_def(SIM_NODE_COLLIDER), "_friction")][0] = ob->smoke.collider_friction;
                link_named(t, sh, cn, "Shapes");
                link_named(t, cn, gas, "Colliders");
            }
        }
        int lm = liquid_modifier_of(s, o);
        if (lm >= 0 && liq >= 0 && s->mods.items[lm].liquid.role != LIQ_DOMAIN) {
            const LiquidSettings* ls = &s->mods.items[lm].liquid;
            liquid_params(ls, list, sizeof list);
            int sh = shape_node(&a, o, SMOKE_SHAPE_MESH);
            int type = ls->role == LIQ_EFFECTOR ? SIM_NODE_COLLIDER
                       : ls->flow_behavior == LIQ_FLOW_OUTFLOW ? SIM_NODE_LIQUID_DRAIN : SIM_NODE_LIQUID_EMITTER;
            int en = add_node(&a, type, 1);
            if (en >= 0 && sh >= 0) {
                Node* nd = &t->nodes[en];
                if (type == SIM_NODE_COLLIDER) {
                    const NodeDef* d = node_def(type);
                    nd->in[socket_index(d, "_friction")][0] = ls->effector_friction;
                    nd->in[socket_index(d, "_thickness")][0] = ls->surface_thickness;
                    nd->in[socket_index(d, "_adhesion")][0] = ls->effector_adhesion;
                    nd->in[socket_index(d, "_buoyancy")][0] = ls->effector_buoyancy ? 1.0f : 0.0f;
                    nd->in[socket_index(d, "_invert")][0] = ls->effector_invert ? 1.0f : 0.0f;
                    nd->in[socket_index(d, "_planar")][0] = ls->effector_planar ? 1.0f : 0.0f;
                } else {
                    node_read_params(nd, list);
                }
                link_named(t, sh, en, "Shapes");
                link_named(t, en, liq, type == SIM_NODE_COLLIDER ? "Colliders" : "Emitters");
            }
        }
        if (ob->collision.use && ter >= 0) {
            int sh = shape_node(&a, o, SMOKE_SHAPE_MESH);
            int cn = add_node(&a, SIM_NODE_COLLIDER, 1);
            if (cn >= 0 && sh >= 0) {
                t->nodes[cn].in[socket_index(node_def(SIM_NODE_COLLIDER), "_friction")][0] = ob->collision.friction;
                link_named(t, sh, cn, "Shapes");
                link_named(t, cn, ter, "Colliders");
            }
        }
        int ft = ob->field.type;
        int ftype = ft == FIELD_TURBULENCE ? SIM_NODE_FORCE_NOISE : ft == FIELD_WIND ? SIM_NODE_FORCE_WIND
                    : ft == FIELD_VORTEX ? SIM_NODE_FORCE_VORTEX : ft == FIELD_FORCE ? SIM_NODE_FORCE_POINT
                    : ft == FIELD_DRAG ? SIM_NODE_FORCE_DRAG : -1;
        if (ftype >= 0 && any_solver >= 0) {
            int fn = add_node(&a, ftype, 2);
            if (fn >= 0) {
                snprintf(t->nodes[fn].image, sizeof t->nodes[fn].image, "%s", ob->name);
                phys_field_params(&ob->field, list, sizeof list);
                node_read_params(&t->nodes[fn], list);
                if (gas >= 0) link_named(t, fn, gas, "Forces");
                if (liq >= 0) link_named(t, fn, liq, "Forces");
                if (ter >= 0) link_named(t, fn, ter, "Forces");
            }
        }
    }
    return a.added;
}

static float tree_right(const NodeTree* t) {
    float x = -1e9f;
    for (int i = 0; i < t->node_count; i++) x = fmaxf(x, t->nodes[i].x + node_def(t->nodes[i].type)->width);
    return t->node_count ? x + 120.0f : 0.0f;
}

int simtree_adopt_scene(Scene* s, NodeTree* t) {
    int* all = malloc(sizeof *all * (size_t)(s->object_count ? s->object_count : 1));
    if (!all) return 0;
    for (int i = 0; i < s->object_count; i++) all[i] = i;
    int n = simtree_adopt(s, t, all, s->object_count, tree_right(t), 0);
    free(all);
    return n;
}

// ======================================================================================================================
// Templates
// ======================================================================================================================

enum { TPL_SCRATCH_GAS, TPL_SCRATCH_LIQUID, TPL_SCRATCH_TERRAIN, TPL_PARTICLES, TPL_FIXED };
#define TPL_TERRAINS 8 // the 6 materials, snow trails and the creature

int simtemplate_count(void) { return TPL_FIXED + smoke_preset_count() + LQP_COUNT + TPL_TERRAINS; }

const SimTemplate* simtemplate_at(int i) {
    static SimTemplate tpl;
    static const char* const terrain_names[TPL_TERRAINS] = { N_("Areia"), N_("Areia molhada"), N_("Terra"), N_("Lama"),
                                                              N_("Neve"), N_("Cascalho"), N_("Rastros na neve"),
                                                              N_("Criatura saindo da terra") };
    memset(&tpl, 0, sizeof tpl);
    if (i < 0 || i >= simtemplate_count()) return NULL;
    if (i < TPL_FIXED) {
        static const SimTemplate fixed[TPL_FIXED] = {
            { N_("Do zero"), N_("Fogo (nodes)"), N_("Forma, emissor, simulação de gás e material, ligados") },
            { N_("Do zero"), N_("Líquido (nodes)"), N_("Uma forma que enche o domínio de água") },
            { N_("Do zero"), N_("Terreno (nodes)"), N_("Um terreno de areia e uma esfera que afunda nele") },
            { N_("Partículas"), N_("Fonte de partículas"), N_("Uma esfera que emite partículas, com vento") },
        };
        return &fixed[i];
    }
    i -= TPL_FIXED;
    if (i < smoke_preset_count()) {
        const SmokePresetDef* p = smoke_preset_at(i);
        tpl.category = N_("Fogo e fumaça");
        tpl.name = p->name;
        tpl.hint = p->hint;
        return &tpl;
    }
    i -= smoke_preset_count();
    if (i < LQP_COUNT) {
        tpl.category = N_("Líquidos");
        tpl.name = liquid_preset_name(i);
        tpl.hint = liquid_preset_tip(i);
        return &tpl;
    }
    i -= LQP_COUNT;
    tpl.category = N_("Terreno");
    tpl.name = terrain_names[i];
    return &tpl;
}

// A ball that sinks into a terrain (the terrain templates): a primitive shape colliding with it, solid and rendered.
static int add_terrain_ball(Scene* s, NodeTree* t, int terrain, vec3 at) {
    float x = t->nodes[terrain].x - 470.0f, y = t->nodes[terrain].y;
    int sh = nodetree_add_node(t, SIM_NODE_SHAPE_PRIMITIVE, x, y), co = nodetree_add_node(t, SIM_NODE_COLLIDER, x + 220.0f, y);
    if (sh < 0 || co < 0) return 0;
    link_named(t, sh, co, "Shapes");
    link_named(t, co, terrain, "Colliders");
    simtree_sync(s, t, at, NULL);
    int o = simnode_object(s, &t->nodes[sh]);
    if (o >= 0) {
        s->objects[o].display_type = DISPLAY_SOLID;
        s->objects[o].hide_render = false;
        // it comes down into the ground (a collider has to move to push the material)
        s->objects[o].loc = v3_add(at, v3(0, 0, 0.9f));
        anim_key_object(s, o, (float)s->frame_start, KEY_LOC, 0, 0);
        s->objects[o].loc = v3_add(at, v3(0, 0, 0.12f));
        anim_key_object(s, o, (float)s->frame_start + 36.0f, KEY_LOC, 0, 0);
    }
    return 2;
}

// The scratch templates: nodes only (the sync makes the objects).
static int build_scratch(Scene* s, NodeTree* t, int which, vec3 at) {
    float x = tree_right(t);
    int before = t->node_count;
    if (which == TPL_SCRATCH_GAS || which == TPL_SCRATCH_LIQUID) {
        bool gas = which == TPL_SCRATCH_GAS;
        int sh = nodetree_add_node(t, SIM_NODE_SHAPE_PRIMITIVE, x, 0);
        int em = nodetree_add_node(t, gas ? SIM_NODE_GAS_EMITTER : SIM_NODE_LIQUID_EMITTER, x + 220, 0);
        int sv = nodetree_add_node(t, gas ? SIM_NODE_GAS : SIM_NODE_LIQUID, x + 470, 0);
        int ma = nodetree_add_node(t, SIM_NODE_MATERIAL, x + 740, 0);
        if (sh < 0 || em < 0 || sv < 0 || ma < 0) return t->node_count - before;
        link_named(t, sh, em, "Shapes");
        link_named(t, em, sv, "Emitters");
        link_named(t, sv, ma, "Simulation");
        if (gas) {
            Node* e = &t->nodes[em];
            e->in[socket_index(node_def(e->type), "fuel")][0] = 2.0f;
            e->in[socket_index(node_def(e->type), "density")][0] = 0.0f;
            int co = nodetree_add_node(t, SIM_NODE_COMBUSTION, x + 220, 420);
            int no = nodetree_add_node(t, SIM_NODE_FORCE_NOISE, x + 220, 640);
            if (co >= 0) link_named(t, co, sv, "Modifiers");
            if (no >= 0) link_named(t, no, sv, "Forces");
        } else {
            Node* e = &t->nodes[em];
            e->in[socket_index(node_def(e->type), "flow_behavior")][0] = (float)LIQ_FLOW_GEOMETRY;
            Node* p = &t->nodes[sh];
            p->in[socket_index(node_def(p->type), "_shape")][0] = SMOKE_SHAPE_BOX;
        }
    } else if (which == TPL_SCRATCH_TERRAIN) {
        int sv = nodetree_add_node(t, SIM_NODE_TERRAIN, x + 470, 0);
        if (sv >= 0) {
            simtree_sync(s, t, at, NULL);
            add_terrain_ball(s, t, sv, at);
        }
    } else if (which == TPL_PARTICLES) {
        int sh = nodetree_add_node(t, SIM_NODE_SHAPE_PRIMITIVE, x, 0);
        int em = nodetree_add_node(t, SIM_NODE_PARTICLE_EMITTER, x + 220, 0);
        int sv = nodetree_add_node(t, SIM_NODE_PARTICLES, x + 470, 0);
        int wi = nodetree_add_node(t, SIM_NODE_FORCE_WIND, x + 220, 420);
        if (sh >= 0 && em >= 0 && sv >= 0) {
            link_named(t, sh, em, "Shapes");
            link_named(t, em, sv, "Emitters");
            if (wi >= 0) link_named(t, wi, sv, "Forces");
        }
    }
    return t->node_count - before;
}

int simtemplate_apply(Scene* s, NodeTree* t, int index, vec3 at) {
    if (!s || !t || index < 0 || index >= simtemplate_count()) return 0;
    if (index < TPL_FIXED) {
        int n = build_scratch(s, t, index, at);
        SimSyncResult r;
        simtree_sync(s, t, at, &r);
        return n;
    }
    int before = s->object_count, i = index - TPL_FIXED;
    if (i < smoke_preset_count()) {
        smoke_preset_apply(s, i, at, NULL);
    } else if ((i -= smoke_preset_count()) < LQP_COUNT) {
        liquid_preset_build(s, i, at);
    } else {
        i -= LQP_COUNT;
        static const int mats[TPL_TERRAINS] = { GRAN_SAND, GRAN_SAND_WET, GRAN_EARTH, GRAN_MUD, GRAN_SNOW, GRAN_GRAVEL, GRAN_SNOW, GRAN_SAND };
        int o = i == 7 ? granular_add_creature(s, at, mats[i]) : granular_add_terrain_plane(s, at, 6.0f, 150, mats[i]);
        GranularSettings* gs = o >= 0 ? granular_terrain_settings(s, o) : NULL;
        if (gs) {
            if (i == 6) gs->mode = GRAN_MODE_TRAILS;
            gs->frame_start = s->frame_start;
            gs->frame_end = s->frame_end;
        }
    }
    int count = s->object_count - before;
    if (count <= 0) return 0;
    int* objs = malloc(sizeof *objs * (size_t)count);
    if (!objs) return 0;
    for (int k = 0; k < count; k++) objs[k] = before + k;
    float x = tree_right(t);
    int first = t->node_count;
    int n = simtree_adopt(s, t, objs, count, x, 0);
    free(objs);
    SimSyncResult r;
    simtree_sync(s, t, at, &r);
    if (index - TPL_FIXED >= smoke_preset_count() + LQP_COUNT && index - TPL_FIXED - smoke_preset_count() - LQP_COUNT != 7)
        for (int k = first; k < t->node_count; k++) // a terrain preset: a ball to sink into it
            if (t->nodes[k].type == SIM_NODE_TERRAIN) {
                n += add_terrain_ball(s, t, k, at);
                break;
            }
    return n;
}

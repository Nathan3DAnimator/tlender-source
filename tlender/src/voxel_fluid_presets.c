// Ready-made voxel fluid scenes (Add > Simulation > Voxels) and the quick effects (Object > Quick Effects): each makes
// a domain with the block materials (liquid in slot 1, gas in slot 2), its sources (shown as wire, out of the render)
// and the solid shapes the fluid runs over (plain meshes: "every mesh is solid" is on in the domain).
#include <float.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "icons_raster.h"
#include "material_presets.h"
#include "modifier.h"
#include "nodes.h"
#include "scene.h"
#include "voxel_fluid.h"
#include "voxel_fluid_presets.h"

static const char* const NAMES[VXP_COUNT] = {
    N_("Cascata de blocos"), N_("Lago enchendo"), N_("Lava em blocos"), N_("Fumaça em blocos"), N_("Gás pesado"),
    N_("Fonte termal"), N_("Água infinita"),
};
static const char* const TIPS[VXP_COUNT] = {
    N_("Uma fonte no alto de uma escada: a água desce degrau por degrau, como no Minecraft"),
    N_("Água por massa enche uma bacia até o nível e transborda"),
    N_("Lava lenta e curta (3 blocos por fonte) desce por degraus"),
    N_("Uma fonte de fumaça no chão: os blocos sobem, se espalham e somem"),
    N_("Um gás verde mais pesado que o ar escorre pelo chão e enche os buracos"),
    N_("Água brota no meio de uma piscina e o vapor sobe dela"),
    N_("Duas fontes em cantos opostos de um buraco 2×2 enchem o buraco de fontes (a água infinita do Minecraft)"),
};

const char* vox_preset_name(int p) { return p >= 0 && p < VXP_COUNT ? NAMES[p] : ""; }
const char* vox_preset_tip(int p) { return p >= 0 && p < VXP_COUNT ? TIPS[p] : ""; }
int vox_preset_icon(int p) {
    static const int ICONS[VXP_COUNT] = { ICON_VOX_LIQUID, ICON_VOX_LIQUID, ICON_VOX_LIQUID, ICON_VOX_GAS, ICON_VOX_GAS,
                                          ICON_VOX_GAS, ICON_VOX_SOURCE };
    return p >= 0 && p < VXP_COUNT ? ICONS[p] : ICON_VOX_LIQUID;
}

// --- materials ------------------------------------------------------------------------------------------------------------
typedef enum VoxMat { VM_WATER, VM_LAVA, VM_SMOKE, VM_TOXIC, VM_STEAM, VM_STONE } VoxMat;

static int find_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

// Principled inputs (nodes.c's order): 0 base color, 2 roughness, 3 IOR, 4 alpha, 17 transmission, 26 emission color,
// 27 emission strength
static int material(Scene* s, int kind) {
    static const char* const names[] = { N_("Água em blocos"), N_("Lava em blocos"), N_("Fumaça em blocos"), N_("Gás tóxico em blocos"),
                                         N_("Vapor em blocos"), N_("Pedra em blocos") };
    const char* name = TR(names[kind]);
    int m = find_material(s, name);
    if (m >= 0) return m;
    m = scene_add_material(s, name);
    if (m < 0) return -1;
    NodeTree* t = s->materials[m].tree;
    int p = t ? nodetree_surface_principled(t) : -1;
    if (p < 0) return m;
    Node* n = &t->nodes[p];
    static const float BASE[][3] = { { 0.12f, 0.32f, 0.95f }, { 0.08f, 0.02f, 0.01f }, { 0.55f, 0.55f, 0.58f },
                                     { 0.35f, 0.85f, 0.15f }, { 0.92f, 0.94f, 0.96f }, { 0.42f, 0.41f, 0.40f } };
    memcpy(n->in[0], BASE[kind], sizeof(float) * 3);
    switch (kind) {
    case VM_WATER: n->in[2][0] = 0.05f, n->in[3][0] = 1.33f, n->in[17][0] = 0.8f; break;
    case VM_LAVA:
        n->in[2][0] = 0.6f;
        n->in[26][0] = 1.0f, n->in[26][1] = 0.32f, n->in[26][2] = 0.05f;
        n->in[27][0] = 5.0f;
        break;
    case VM_STONE: n->in[2][0] = 0.85f; break;
    default: { // a gas: its alpha is the block's density (the "density" attribute the simulation writes)
        n->in[2][0] = 0.9f;
        int a = nodetree_add_node(t, NODE_ATTRIBUTE, n->x - 260.0f, n->y - 120.0f);
        if (a >= 0) {
            snprintf(t->nodes[a].image, sizeof t->nodes[a].image, "%s", "density");
            p = nodetree_surface_principled(t); // the add may have moved the nodes
            if (p >= 0) nodetree_link(t, a, 2, p, 4);
        } else n->in[4][0] = 0.5f;
        break;
    }
    }
    return m;
}

// The domain's two slots: the liquid's and the gas's materials
static void domain_materials(Scene* s, int o, int liquid, int gas) {
    Object* ob = &s->objects[o];
    ob->slot_count = 2;
    ob->mat_slots[0] = liquid;
    ob->mat_slots[1] = gas;
    ob->active_slot = 0;
}

// --- objects --------------------------------------------------------------------------------------------------------------
static int box(Scene* s, const char* name, vec3 center, vec3 size) {
    int o = scene_add_primitive(s, PRIM_CUBE, center);
    if (o < 0) return -1;
    s->objects[o].scale = v3_scale(size, 0.5f); // the cube is 2 m
    scene_rename_object(s, o, TR(name));
    return o;
}

static int solid(Scene* s, const char* name, vec3 center, vec3 size) {
    int o = box(s, name, center, size);
    if (o >= 0) object_set_material(&s->objects[o], material(s, VM_STONE));
    return o;
}

static VoxelFluidSettings* domain(Scene* s, int o, float block) {
    int m = vox_add(s, o, VOX_DOMAIN);
    if (m < 0) return NULL;
    VoxelFluidSettings* vs = &s->mods.items[m].voxel;
    vs->block_size = block;
    return vs;
}

// A source: shown as wire, out of the render (the fluid it makes is the domain's)
static VoxelFluidSettings* source(Scene* s, int o, int substance, int mode) {
    if (o < 0) return NULL;
    int m = vox_add(s, o, VOX_SOURCE);
    if (m < 0) return NULL;
    VoxelFluidSettings* vs = &s->mods.items[m].voxel;
    vs->substance = (uint8_t)substance;
    vs->emit_mode = (uint8_t)mode;
    s->objects[o].display_type = DISPLAY_WIRE;
    s->objects[o].hide_render = true;
    return vs;
}

int vox_preset_build(Scene* s, int preset, vec3 at) {
    if (preset < 0 || preset >= VXP_COUNT) return -1;
    scene_deselect_all(s);
    int d = -1;
    VoxelFluidSettings* vs;
    int water = material(s, VM_WATER), smoke = material(s, VM_SMOKE);
    switch (preset) {
    case VXP_CASCADE: // three steps down along x, a source on the top one
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 2)), v3(6, 3, 4));
        domain(s, d, 0.25f);
        domain_materials(s, d, water, smoke);
        solid(s, N_("Degrau"), v3_add(at, v3(-2.25f, 0, 1.5f)), v3(1.5f, 3, 3));
        solid(s, N_("Degrau"), v3_add(at, v3(-0.75f, 0, 1.0f)), v3(1.5f, 3, 2));
        solid(s, N_("Degrau"), v3_add(at, v3(0.75f, 0, 0.5f)), v3(1.5f, 3, 1));
        source(s, box(s, N_("Fonte"), v3_add(at, v3(-2.875f, 0.125f, 3.125f)), v3(0.25f, 0.25f, 0.25f)), VOX_LIQUID, VOX_EMIT_ALWAYS);
        break;
    case VXP_POOL: // a basin with a low wall on one side: the water fills it level and runs over the wall
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 1.25f)), v3(5, 4, 2.5f));
        vs = domain(s, d, 0.25f);
        if (vs) vs->liquid_rule = VOX_RULE_MASS, vs->liquid_rate = 12.0f;
        domain_materials(s, d, water, smoke);
        solid(s, N_("Parede"), v3_add(at, v3(0, -1.375f, 0.75f)), v3(3, 0.25f, 1.5f));
        solid(s, N_("Parede"), v3_add(at, v3(0, 1.375f, 0.75f)), v3(3, 0.25f, 1.5f));
        solid(s, N_("Parede"), v3_add(at, v3(-1.625f, 0, 0.75f)), v3(0.25f, 3.0f, 1.5f));
        solid(s, N_("Parede baixa"), v3_add(at, v3(1.625f, 0, 0.5f)), v3(0.25f, 3.0f, 1.0f));
        source(s, box(s, N_("Fonte"), v3_add(at, v3(-0.875f, 0.125f, 2.125f)), v3(0.25f, 0.25f, 0.25f)), VOX_LIQUID, VOX_EMIT_ALWAYS);
        break;
    case VXP_LAVA:
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 1.5f)), v3(5, 3, 3));
        vs = domain(s, d, 0.25f);
        if (vs) vs->liquid_reach = 3, vs->liquid_search = 2, vs->liquid_rate = 2.0f, vs->infinite_sources = false;
        domain_materials(s, d, material(s, VM_LAVA), smoke);
        solid(s, N_("Degrau"), v3_add(at, v3(-1.75f, 0, 1.0f)), v3(1.5f, 3, 2));
        solid(s, N_("Degrau"), v3_add(at, v3(-0.5f, 0, 0.5f)), v3(1.0f, 3, 1));
        source(s, box(s, N_("Fonte de lava"), v3_add(at, v3(-2.125f, 0.125f, 2.125f)), v3(0.25f, 0.25f, 0.25f)), VOX_LIQUID, VOX_EMIT_ALWAYS);
        break;
    case VXP_SMOKE: // smoke rising from the ground around a pillar
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 2.5f)), v3(3, 3, 5));
        vs = domain(s, d, 0.2f);
        if (vs) vs->gas_buoyancy = 0.6f, vs->gas_spread = 0.5f, vs->gas_dissipation = 0.12f, vs->gas_rate = 12.0f;
        domain_materials(s, d, water, smoke);
        solid(s, N_("Pilar"), v3_add(at, v3(0.2f, 0.2f, 3.0f)), v3(0.6f, 0.6f, 0.4f));
        source(s, box(s, N_("Fonte de fumaça"), v3_add(at, v3(0, 0, 0.2f)), v3(0.6f, 0.6f, 0.4f)), VOX_GAS, VOX_EMIT_ALWAYS);
        break;
    case VXP_HEAVY_GAS: // a heavy gas pouring out of a vent and filling the low ground between boxes
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 1.0f)), v3(6, 6, 2));
        vs = domain(s, d, 0.25f);
        if (vs) vs->gas_buoyancy = -0.5f, vs->gas_spread = 0.7f, vs->gas_dissipation = 0.02f, vs->borders = VOX_BORDER_ALL;
        domain_materials(s, d, water, material(s, VM_TOXIC));
        solid(s, N_("Caixa"), v3_add(at, v3(1.0f, 1.0f, 0.5f)), v3(1, 1, 1));
        solid(s, N_("Caixa"), v3_add(at, v3(-1.5f, 1.25f, 0.25f)), v3(1.5f, 0.5f, 0.5f));
        solid(s, N_("Caixa"), v3_add(at, v3(0.5f, -1.75f, 0.75f)), v3(2, 0.5f, 1.5f));
        source(s, box(s, N_("Saída de gás"), v3_add(at, v3(-2.0f, -2.0f, 0.75f)), v3(0.5f, 0.5f, 0.5f)), VOX_GAS, VOX_EMIT_ALWAYS);
        break;
    case VXP_HOT_SPRING: { // water springing up in a pool, steam rising from it
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 2)), v3(4, 4, 4));
        vs = domain(s, d, 0.25f);
        if (vs) vs->gas_buoyancy = 0.5f, vs->gas_dissipation = 0.25f;
        domain_materials(s, d, water, material(s, VM_STEAM));
        solid(s, N_("Borda"), v3_add(at, v3(0, -1.375f, 0.5f)), v3(2.5f, 0.25f, 1.0f));
        solid(s, N_("Borda"), v3_add(at, v3(0, 1.375f, 0.5f)), v3(2.5f, 0.25f, 1.0f));
        solid(s, N_("Borda"), v3_add(at, v3(-1.375f, 0, 0.5f)), v3(0.25f, 2.5f, 1.0f));
        solid(s, N_("Borda"), v3_add(at, v3(1.375f, 0, 0.5f)), v3(0.25f, 2.5f, 1.0f));
        source(s, box(s, N_("Fonte"), v3_add(at, v3(0.125f, 0.125f, 0.125f)), v3(0.25f, 0.25f, 0.25f)), VOX_LIQUID, VOX_EMIT_ALWAYS);
        VoxelFluidSettings* g = source(s, box(s, N_("Vapor"), v3_add(at, v3(0, 0, 0.9f)), v3(2.0f, 2.0f, 0.2f)), VOX_GAS, VOX_EMIT_ALWAYS);
        if (g) g->gas_amount = 0.35f;
        break;
    }
    case VXP_INFINITE: // a pit of 2 x 2 blocks, one deep, in the ground; two sources in opposite corners, once
        d = box(s, N_("Domínio de voxels"), v3_add(at, v3(0, 0, 0.5f)), v3(2, 2, 1));
        domain(s, d, 0.25f);
        domain_materials(s, d, water, smoke);
        solid(s, N_("Chão"), v3_add(at, v3(0, -0.625f, 0.125f)), v3(2, 0.75f, 0.25f));
        solid(s, N_("Chão"), v3_add(at, v3(0, 0.625f, 0.125f)), v3(2, 0.75f, 0.25f));
        solid(s, N_("Chão"), v3_add(at, v3(-0.625f, 0, 0.125f)), v3(0.75f, 0.5f, 0.25f));
        solid(s, N_("Chão"), v3_add(at, v3(0.625f, 0, 0.125f)), v3(0.75f, 0.5f, 0.25f));
        source(s, box(s, N_("Fonte"), v3_add(at, v3(-0.125f, -0.125f, 0.125f)), v3(0.25f, 0.25f, 0.25f)), VOX_LIQUID, VOX_EMIT_ONCE);
        source(s, box(s, N_("Fonte"), v3_add(at, v3(0.125f, 0.125f, 0.125f)), v3(0.25f, 0.25f, 0.25f)), VOX_LIQUID, VOX_EMIT_ONCE);
        break;
    }
    if (d < 0) return -1;
    VoxelFluidSettings* dv = vox_settings_of(s, d);
    if (dv) dv->frame_start = s->frame_start, dv->frame_end = s->frame_end;
    scene_select_only(s, d);
    return d;
}

int vox_quick(Scene* s, int substance) {
    int sel[256], n = 0;
    vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (int i = 0; i < s->object_count && n < 256; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || o->type != OBJ_MESH || vox_is_domain(s, i)) continue;
        vec3 a, b;
        object_world_bounds(s, o, &a, &b);
        lo = v3_min(lo, a), hi = v3_max(hi, b);
        sel[n++] = i;
    }
    if (!n) return -1;
    for (int k = 0; k < n; k++) source(s, sel[k], substance, VOX_EMIT_ALWAYS);
    // the domain like the Quick Liquid's: 1 m around the objects and 2 m below them (room to fall and spread); a gas
    // gets its room above them instead
    vec3 center = v3_scale(v3_add(lo, hi), 0.5f);
    vec3 half = v3_add(v3_scale(v3_sub(hi, lo), 0.5f), v3(1.0f, 1.0f, 2.0f));
    center.z += substance == VOX_GAS ? 1.0f : -1.0f;
    int d = box(s, substance == VOX_GAS ? N_("Domínio do gás em voxels") : N_("Domínio do líquido em voxels"), center, v3_scale(half, 2.0f));
    if (d < 0) return -1;
    domain(s, d, 0.25f);
    domain_materials(s, d, material(s, VM_WATER), material(s, VM_SMOKE));
    VoxelFluidSettings* dv = vox_settings_of(s, d);
    if (dv) dv->frame_start = s->frame_start, dv->frame_end = s->frame_end;
    scene_select_only(s, d);
    return d;
}

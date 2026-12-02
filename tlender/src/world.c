#include "world.h"

#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "shgroup.h"

void world_render_capture(WorldRenderState* out, const RenderSettings* r) {
    memset(out, 0, sizeof *out);
    for (int c = 0; c < 3; c++) out->color[c] = r->world_color[c];
    out->strength = r->world_strength;
    out->exposure = r->exposure;
    out->film_transparent = r->film_transparent;
    out->volume = r->world_volume;
}

void world_render_restore(RenderSettings* r, const WorldRenderState* st) {
    for (int c = 0; c < 3; c++) r->world_color[c] = st->color[c];
    r->world_strength = st->strength;
    r->exposure = st->exposure;
    r->film_transparent = st->film_transparent;
    r->world_volume = st->volume;
}

void world_free(World* w) {
    free(w->tree);
    w->tree = NULL;
}

bool world_copy(World* dst, const World* src) {
    *dst = *src;
    dst->tree = NULL;
    if (!src->tree) return true;
    dst->tree = malloc(sizeof *dst->tree);
    if (!dst->tree) return false;
    memcpy(dst->tree, src->tree, sizeof *dst->tree);
    return true;
}

void nodetree_default_world(NodeTree* t, const float color[3], float strength) {
    nodetree_init(t);
    int bg = nodetree_add_node(t, NODE_BACKGROUND, -200.0f, -40.0f);
    int out = nodetree_add_node(t, NODE_OUTPUT_WORLD, 120.0f, -40.0f);
    if (bg >= 0) {
        for (int c = 0; c < 3; c++) t->nodes[bg].in[0][c] = color[c];
        t->nodes[bg].in[1][0] = strength;
    }
    if (bg >= 0 && out >= 0) nodetree_link(t, bg, 0, out, 0);
    t->active = out;
    t->view_x = -260.0f;
    t->view_y = -80.0f;
}

bool world_ensure_tree(World* w, const RenderSettings* r) {
    if (!w->name[0]) strcpy(w->name, "World");
    if (w->tree) return true;
    w->tree = malloc(sizeof *w->tree);
    if (!w->tree) return false;
    nodetree_default_world(w->tree, r->world_color, r->world_strength);
    return true;
}

int nodetree_world_output(const NodeTree* t) {
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == NODE_OUTPUT_WORLD) return i;
    return -1;
}

int world_background_node(const NodeTree* t) {
    int o = nodetree_world_output(t);
    int l = o >= 0 ? nodetree_input_link(t, o, 0) : -1;
    if (l < 0) return -1;
    int f = t->links[l].from;
    return t->nodes[f].type == NODE_BACKGROUND && t->links[l].from_sock == 0 ? f : -1;
}

bool world_constant_radiance(const World* w, const RenderSettings* r, float rgb[3]) {
    if (!w->tree) {
        for (int c = 0; c < 3; c++) rgb[c] = r->world_color[c] * r->world_strength;
        return true;
    }
    const NodeTree* t = w->tree;
    int o = nodetree_world_output(t);
    if (o < 0 || nodetree_input_link(t, o, 0) < 0) { // nothing: black, as in Blender
        rgb[0] = rgb[1] = rgb[2] = 0.0f;
        return true;
    }
    int bg = world_background_node(t);
    if (bg < 0 || nodetree_input_link(t, bg, 0) >= 0 || nodetree_input_link(t, bg, 1) >= 0) return false;
    for (int c = 0; c < 3; c++) rgb[c] = t->nodes[bg].in[0][c] * t->nodes[bg].in[1][0];
    return true;
}

int world_map_width(const World* w, int env_image_width) {
    if (w->sampling == WORLD_SAMPLING_NONE) return 0;
    if (w->sampling == WORLD_SAMPLING_MANUAL) {
        int m = w->map_resolution > 0 ? w->map_resolution : WORLD_MAP_DEFAULT;
        return m < 16 ? 16 : m > WORLD_MAP_MAX ? WORLD_MAP_MAX : m;
    }
    // Auto: a cell per few texels of the largest environment texture; procedural worlds are smooth
    int m = env_image_width > 0 ? env_image_width / 4 : 256;
    return m < 256 ? 256 : m > WORLD_MAP_DEFAULT ? WORLD_MAP_DEFAULT : m;
}

// A group's instance goes where every node inside it goes (the groups inside too; their Group Input / Output anywhere).
static bool group_goes(int type, bool (*goes)(int), int depth) {
    if (shgroup_type_role(type) != SHG_ROLE_INSTANCE) return true;
    const ShGroup* g = shgroup_of_type(type);
    if (!g || depth > SHG_MAX_DEPTH) return false;
    for (int i = 0; i < g->tree->node_count; i++) {
        int inner = g->tree->nodes[i].type;
        if (node_type_is_shgroup(inner) ? !group_goes(inner, goes, depth + 1) : !goes(inner)) return false;
    }
    return true;
}

static bool in_world_group_node(int type) { return type != NODE_OUTPUT_MATERIAL && node_type_in_world(type); }
static bool in_material_group_node(int type) { return type != NODE_OUTPUT_WORLD && type != NODE_BACKGROUND; }

bool node_type_in_world(int type) {
    if (node_type_is_shgroup(type)) return group_goes(type, in_world_group_node, 0);
    switch (type) {
    case NODE_OUTPUT_MATERIAL:
    case NODE_BSDF_PRINCIPLED:
    case NODE_BSDF_DIFFUSE:
    case NODE_BSDF_GLOSSY:
    case NODE_BSDF_GLASS:
    case NODE_BSDF_TRANSLUCENT:
    case NODE_BSDF_TRANSPARENT:
    case NODE_BSDF_SHEEN:
    case NODE_SUBSURFACE_SCATTERING:
    case NODE_BSDF_HAIR_PRINCIPLED:
    case NODE_BSDF_HAIR:
    case NODE_BSDF_HAIR_TOON:
    case NODE_BSDF_TOON:
    case NODE_BSDF_METALLIC:
    case NODE_BSDF_REFRACTION:
    case NODE_LAYER_SHADER:
    case NODE_BUMP:
    case NODE_NORMAL_MAP:
    case NODE_DISPLACEMENT:
    case NODE_VECTOR_DISPLACEMENT:
    case NODE_UV_MAP:
    case NODE_HAIR_INFO:
    case NODE_PARTICLE_INFO:
    case NODE_AMBIENT_OCCLUSION:
    case NODE_BEVEL:
    case NODE_WIREFRAME:
    case NODE_RAIN_INFO:
    case NODE_WET_SURFACE:
    case NODE_TEX_RAIN_RIPPLES:
    case NODE_TEX_RAIN_DROPS: return false;
    default: return !(type >= NODE_SIM_FIRST && type <= NODE_SIM_LAST_SHADER);
    }
}

bool node_type_in_material(int type) {
    if (node_type_is_shgroup(type)) return group_goes(type, in_material_group_node, 0);
    return in_material_group_node(type);
}

void world_set_color(World* w, RenderSettings* r, const float rgb[3], float strength) {
    for (int c = 0; c < 3; c++) r->world_color[c] = rgb[c];
    r->world_strength = strength;
    int bg = w->tree ? world_background_node(w->tree) : -1;
    if (bg < 0) return;
    for (int c = 0; c < 3; c++) w->tree->nodes[bg].in[0][c] = rgb[c];
    w->tree->nodes[bg].in[1][0] = strength;
}

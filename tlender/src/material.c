#include "material.h"
#include "shgroup.h"
#include "svm_compile.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool material_init(Material* m, const char* name) {
    memset(m, 0, sizeof *m);
    snprintf(m->name, sizeof m->name, "%s", name && name[0] ? name : "Material");
    m->tree = malloc(sizeof *m->tree);
    if (!m->tree) return false;
    nodetree_default_material(m->tree);
    return true;
}

void material_free(Material* m) {
    free(m->tree);
    m->tree = NULL;
}

void material_detach_instance(Material* m) {
    m->instance_of = 0;
    m->override_count = 0;
    m->parent_key = m->self_key = 0;
}

bool material_copy(Material* dst, const Material* src) {
    *dst = *src;
    dst->tree = NULL;
    dst->tree = malloc(sizeof *dst->tree);
    if (!dst->tree) return false;
    if (src->tree) memcpy(dst->tree, src->tree, sizeof *dst->tree);
    else nodetree_default_material(dst->tree);
    return true;
}

// The albedo a hair absorption gives (the inverse of Cycles' Direct Coloring at radial roughness 0.3)
static void hair_albedo_of_sigma(const float sigma[3], float out[3]) {
    for (int c = 0; c < 3; c++) out[c] = expf(-sqrtf(sigma[c] > 0.0f ? sigma[c] : 0.0f) * 5.888f);
}

// The shader on the surface (through Mix / Add Shader: the first one), -1
static int surface_shader(const NodeTree* t) {
    int o = nodetree_output_node(t);
    int l = o >= 0 ? nodetree_input_link(t, o, 0) : -1;
    for (int depth = 0; l >= 0 && depth < 64; depth++) {
        int f = t->links[l].from, type = t->nodes[f].type;
        if (type != NODE_MIX_SHADER && type != NODE_ADD_SHADER && type != NODE_LAYER_SHADER) return f;
        int a = type == NODE_ADD_SHADER ? 0 : 1; // Mix: the first shader; Layer: the top
        l = nodetree_input_link(t, f, a);
        if (l < 0) l = nodetree_input_link(t, f, a + 1);
    }
    return -1;
}

void material_viewport_color(const Material* m, float out[3]) {
    out[0] = out[1] = out[2] = 0.8f;
    if (!m->tree) return;
    const NodeTree* t = m->tree;
    int p = nodetree_surface_principled(t);
    if (p < 0) p = surface_shader(t); // other shaders: their color input (hair: the fiber's albedo)
    if (p < 0 || nodetree_input_link(t, p, 0) >= 0) return;
    const Node* n = &t->nodes[p];
    switch (n->type) {
    case NODE_BSDF_TRANSPARENT:
    case NODE_PRINCIPLED_VOLUME:
    case NODE_VOLUME_ABSORPTION:
    case NODE_VOLUME_SCATTER: return;
    case NODE_BSDF_HAIR_PRINCIPLED:
        if (n->prop[1] == HAIR_PARAM_MELANIN) { // Cycles' melanin absorption
            float mel = -logf(fmaxf(1.0f - n->in[1][0], 0.0001f)), red = n->in[2][0];
            float sigma[3] = { mel * ((1.0f - red) * 0.506f + red * 0.343f), mel * ((1.0f - red) * 0.841f + red * 0.733f),
                               mel * ((1.0f - red) * 1.653f + red * 1.924f) };
            hair_albedo_of_sigma(sigma, out);
            for (int c = 0; c < 3; c++) out[c] *= n->in[3][c]; // the tint
            return;
        }
        if (n->prop[1] == HAIR_PARAM_ABSORPTION) {
            hair_albedo_of_sigma(n->in[4], out);
            return;
        }
        break;
    case NODE_BSDF_HAIR_TOON:
        for (int c = 0; c < 3; c++) out[c] = 0.5f * (n->in[0][c] + n->in[1][c]); // between the root and the tip
        return;
    default: break;
    }
    memcpy(out, n->in[0], sizeof(float) * 3);
}

void material_viewport_pbr(const Material* m, float color[3], float* metallic, float* roughness) {
    material_viewport_color(m, color);
    *metallic = 0.0f;
    *roughness = 0.5f;
    if (!m->tree) return;
    int p = nodetree_surface_principled(m->tree);
    if (p < 0) { // the simulation shaders (water, ice, fabric...): their Roughness input, if any
        int s = surface_shader(m->tree);
        if (s >= 0 && m->tree->nodes[s].type == NODE_BSDF_METALLIC) { // the Metallic BSDF: a metal of its roughness
            *metallic = 1.0f;
            if (nodetree_input_link(m->tree, s, 4) < 0) *roughness = m->tree->nodes[s].in[4][0];
            return;
        }
        const NodeDef* d = s >= 0 && svm_is_sim_shader(m->tree->nodes[s].type) ? node_def(m->tree->nodes[s].type) : NULL;
        for (int i = 0; d && i < d->nin; i++)
            if (strcmp(d->in[i].name, "Roughness") == 0 && nodetree_input_link(m->tree, s, i) < 0) *roughness = m->tree->nodes[s].in[i][0];
        return;
    }
    if (nodetree_input_link(m->tree, p, 1) < 0) *metallic = m->tree->nodes[p].in[1][0];
    if (nodetree_input_link(m->tree, p, 2) < 0) *roughness = m->tree->nodes[p].in[2][0];
}

bool material_has_volume(const Material* m) {
    int o = m && m->tree ? nodetree_output_node(m->tree) : -1;
    // through node groups: only something real feeding the Volume makes it one
    return o >= 0 && m->tree->nodes[o].type == NODE_OUTPUT_MATERIAL && shgroup_input_source_linked(m->tree, o, 1);
}

bool material_volume_only(const Material* m) {
    int o = m && m->tree ? nodetree_output_node(m->tree) : -1;
    return material_has_volume(m) && !shgroup_input_source_linked(m->tree, o, 0);
}

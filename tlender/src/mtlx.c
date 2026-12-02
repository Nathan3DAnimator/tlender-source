// MaterialX networks (mtlx.h): the Principled BSDF <-> the shading models' inputs, .mtlx documents (a small XML reader
// and writer of their own) and the graph the USD exporter and importer share.
#include "mtlx.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "material.h"
#include "nodes.h"
#include "platform.h"
#include "scene.h"
#include "shgroup.h"

const char* mtlx_model_name(MtlxModel m) {
    switch (m) {
    case MTLX_STANDARD_SURFACE: return N_("Standard Surface");
    case MTLX_OPEN_PBR: return N_("OpenPBR");
    default: return "";
    }
}

// --- Graph ----------------------------------------------------------------------------------------------------------

void mtlx_graph_init(MtlxGraph* g) {
    memset(g, 0, sizeof *g);
    g->surface = -1;
}

void mtlx_graph_free(MtlxGraph* g) {
    free(g->nodes);
    mtlx_graph_init(g);
}

void mtlx_graphs_free(MtlxGraph* graphs, int count) {
    for (int i = 0; graphs && i < count; i++) mtlx_graph_free(&graphs[i]);
    free(graphs);
}

int mtlx_add_node(MtlxGraph* g, const char* cat, const char* name, const char* type) {
    if (g->n >= g->cap) {
        int cap = g->cap ? g->cap * 2 : 8;
        MtlxNode* n = realloc(g->nodes, sizeof *n * (size_t)cap);
        if (!n) return -1;
        g->nodes = n;
        g->cap = cap;
    }
    MtlxNode* n = &g->nodes[g->n];
    memset(n, 0, sizeof *n);
    snprintf(n->cat, sizeof n->cat, "%s", cat);
    snprintf(n->name, sizeof n->name, "%s", name);
    snprintf(n->type, sizeof n->type, "%s", type);
    return g->n++;
}

MtlxIn* mtlx_set_input(MtlxNode* n, const char* name, const char* type) {
    for (int i = 0; i < n->nin; i++)
        if (strcmp(n->in[i].name, name) == 0) return &n->in[i];
    if (n->nin >= MTLX_MAX_INPUTS) return NULL;
    MtlxIn* in = &n->in[n->nin++];
    memset(in, 0, sizeof *in);
    snprintf(in->name, sizeof in->name, "%s", name);
    snprintf(in->type, sizeof in->type, "%s", type);
    in->node = -1;
    return in;
}

const MtlxIn* mtlx_input(const MtlxNode* n, const char* name) {
    for (int i = 0; i < n->nin; i++)
        if (strcmp(n->in[i].name, name) == 0) return &n->in[i];
    return NULL;
}

int mtlx_find_node(const MtlxGraph* g, const char* name) {
    for (int i = 0; i < g->n; i++)
        if (strcmp(g->nodes[i].name, name) == 0) return i;
    return -1;
}

int mtlx_model_of(const char* cat) {
    if (strcmp(cat, "standard_surface") == 0) return MTLX_STANDARD_SURFACE;
    if (strcmp(cat, "open_pbr_surface") == 0) return MTLX_OPEN_PBR;
    return -1;
}

static int type_comps(const char* t) {
    if (strcmp(t, "float") == 0 || strcmp(t, "integer") == 0 || strcmp(t, "boolean") == 0) return 1;
    if (strcmp(t, "vector2") == 0) return 2;
    if (strcmp(t, "color3") == 0 || strcmp(t, "vector3") == 0) return 3;
    if (strcmp(t, "color4") == 0 || strcmp(t, "vector4") == 0) return 4;
    return 0;
}

static MtlxIn* set_value(MtlxNode* n, const char* name, const char* type, const float* v) {
    MtlxIn* in = mtlx_set_input(n, name, type);
    if (!in) return NULL;
    in->nv = type_comps(type);
    for (int k = 0; k < in->nv; k++) in->v[k] = v[k];
    in->node = -1;
    return in;
}

static MtlxIn* set_link(MtlxNode* n, const char* name, const char* type, int node) {
    MtlxIn* in = mtlx_set_input(n, name, type);
    if (!in) return NULL;
    in->nv = 0;
    in->node = node;
    return in;
}

// --- The shading models' inputs -------------------------------------------------------------------------------------

typedef struct MtlxParam {
    const char* sock;  // the Principled BSDF socket
    const char* in;    // the model's input
    const char* type;  // float, color3 or vector3
    float scale;       // model value = socket value * scale
    float def[3];      // the model's default (an input the document leaves out)
    bool write_only;   // written with the socket's value (and texture), not read back (subsurface_color = Base Color)
} MtlxParam;

// Autodesk Standard Surface 1.0.1 (its nodedef's defaults). Base weight is written 1 and multiplied into the color on
// reading; specular is twice the Specular IOR Level (0.5 = the IOR's own reflectance, specular 1).
static const MtlxParam SS_PARAMS[] = {
    { "Base Color", "base_color", "color3", 1.0f, { 0.8f, 0.8f, 0.8f }, false },
    { "Metallic", "metalness", "float", 1.0f, { 0.0f }, false },
    { "Diffuse Roughness", "diffuse_roughness", "float", 1.0f, { 0.0f }, false },
    { "Roughness", "specular_roughness", "float", 1.0f, { 0.2f }, false },
    { "IOR", "specular_IOR", "float", 1.0f, { 1.5f }, false },
    { "Specular IOR Level", "specular", "float", 2.0f, { 1.0f }, false },
    { "Specular Tint", "specular_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Anisotropic", "specular_anisotropy", "float", 1.0f, { 0.0f }, false },
    { "Anisotropic Rotation", "specular_rotation", "float", 1.0f, { 0.0f }, false },
    { "Transmission Weight", "transmission", "float", 1.0f, { 0.0f }, false },
    { "Base Color", "transmission_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, true },
    { "Subsurface Weight", "subsurface", "float", 1.0f, { 0.0f }, false },
    { "Base Color", "subsurface_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, true },
    { "Subsurface Radius", "subsurface_radius", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Subsurface Scale", "subsurface_scale", "float", 1.0f, { 1.0f }, false },
    { "Subsurface Anisotropy", "subsurface_anisotropy", "float", 1.0f, { 0.0f }, false },
    { "Sheen Weight", "sheen", "float", 1.0f, { 0.0f }, false },
    { "Sheen Tint", "sheen_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Sheen Roughness", "sheen_roughness", "float", 1.0f, { 0.3f }, false },
    { "Coat Weight", "coat", "float", 1.0f, { 0.0f }, false },
    { "Coat Tint", "coat_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Coat Roughness", "coat_roughness", "float", 1.0f, { 0.1f }, false },
    { "Coat IOR", "coat_IOR", "float", 1.0f, { 1.5f }, false },
    { "Emission Strength", "emission", "float", 1.0f, { 0.0f }, false },
    { "Emission Color", "emission_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Thin Film Thickness", "thin_film_thickness", "float", 1.0f, { 0.0f }, false },
    { "Thin Film IOR", "thin_film_IOR", "float", 1.0f, { 1.5f }, false },
    { "Alpha", "opacity", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
};

// OpenPBR Surface 1.1 (I35; its nodedef's defaults). The Principled BSDF follows OpenPBR closely: specular_weight is twice
// the Specular IOR Level, the subsurface radius is the scale and the Principled's radius its per-channel scale, the
// thin film thickness goes from nanometers to micrometers (with thin_film_weight 1 when there is a film; a weight of 0
// reads back as no film), sheen is OpenPBR's fuzz, emission_luminance takes the Emission Strength as it is. The
// Anisotropic Rotation has no input (OpenPBR turns the anisotropy by geometry_tangent): a rotation is reported as
// approximated.
static const MtlxParam OPBR_PARAMS[] = {
    { "Base Color", "base_color", "color3", 1.0f, { 0.8f, 0.8f, 0.8f }, false },
    { "Metallic", "base_metalness", "float", 1.0f, { 0.0f }, false },
    { "Diffuse Roughness", "base_diffuse_roughness", "float", 1.0f, { 0.0f }, false },
    { "Specular IOR Level", "specular_weight", "float", 2.0f, { 1.0f }, false },
    { "Specular Tint", "specular_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Roughness", "specular_roughness", "float", 1.0f, { 0.3f }, false },
    { "IOR", "specular_ior", "float", 1.0f, { 1.5f }, false },
    { "Anisotropic", "specular_roughness_anisotropy", "float", 1.0f, { 0.0f }, false },
    { "Transmission Weight", "transmission_weight", "float", 1.0f, { 0.0f }, false },
    { "Base Color", "transmission_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, true },
    { "Transmission Dispersion Scale", "transmission_dispersion_scale", "float", 1.0f, { 0.0f }, false },
    { "Transmission Dispersion Abbe Number", "transmission_dispersion_abbe_number", "float", 1.0f, { 20.0f }, false },
    { "Subsurface Weight", "subsurface_weight", "float", 1.0f, { 0.0f }, false },
    { "Base Color", "subsurface_color", "color3", 1.0f, { 0.8f, 0.8f, 0.8f }, true },
    { "Subsurface Scale", "subsurface_radius", "float", 1.0f, { 1.0f }, false },
    { "Subsurface Radius", "subsurface_radius_scale", "color3", 1.0f, { 1.0f, 0.5f, 0.25f }, false },
    { "Subsurface Anisotropy", "subsurface_scatter_anisotropy", "float", 1.0f, { 0.0f }, false },
    { "Sheen Weight", "fuzz_weight", "float", 1.0f, { 0.0f }, false },
    { "Sheen Tint", "fuzz_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Sheen Roughness", "fuzz_roughness", "float", 1.0f, { 0.5f }, false },
    { "Coat Weight", "coat_weight", "float", 1.0f, { 0.0f }, false },
    { "Coat Tint", "coat_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Coat Roughness", "coat_roughness", "float", 1.0f, { 0.0f }, false },
    { "Coat IOR", "coat_ior", "float", 1.0f, { 1.6f }, false },
    { "Thin Film Thickness", "thin_film_thickness", "float", 0.001f, { 0.5f }, false },
    { "Thin Film IOR", "thin_film_ior", "float", 1.0f, { 1.4f }, false },
    { "Emission Strength", "emission_luminance", "float", 1.0f, { 0.0f }, false },
    { "Emission Color", "emission_color", "color3", 1.0f, { 1.0f, 1.0f, 1.0f }, false },
    { "Alpha", "geometry_opacity", "float", 1.0f, { 1.0f }, false },
};

typedef struct MtlxModelDef {
    const char* cat;
    const MtlxParam* params;
    int count;
    const char* normal;  // the normal input
    const char* weight;  // the base weight written 1 and multiplied into the base color on reading ("" none)
} MtlxModelDef;

static const MtlxModelDef MODELS[MTLX_MODEL_COUNT] = {
    { "standard_surface", SS_PARAMS, (int)(sizeof SS_PARAMS / sizeof SS_PARAMS[0]), "normal", "base" },
    { "open_pbr_surface", OPBR_PARAMS, (int)(sizeof OPBR_PARAMS / sizeof OPBR_PARAMS[0]), "geometry_normal", "base_weight" },
};

static const MtlxModelDef* model_def(int m) { return m >= 0 && m < MTLX_MODEL_COUNT && MODELS[m].count ? &MODELS[m] : NULL; }

bool mtlx_model_available(MtlxModel m) { return model_def((int)m) != NULL; }

// The textures a PBR description holds, by the socket they feed.
static IoTexture* pbr_tex(IoPbr* p, const char* sock) {
    if (strcmp(sock, "Base Color") == 0) return &p->base_color_tex;
    if (strcmp(sock, "Metallic") == 0) return &p->metallic_tex;
    if (strcmp(sock, "Roughness") == 0) return &p->roughness_tex;
    if (strcmp(sock, "Alpha") == 0) return &p->alpha_tex;
    if (strcmp(sock, "Emission Color") == 0) return &p->emission_tex;
    if (strcmp(sock, "Transmission Weight") == 0) return &p->transmission_tex;
    return NULL;
}

static int principled_sock(const char* name) {
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int i = 0; d && i < d->nin; i++)
        if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

// --- Material -> graph ----------------------------------------------------------------------------------------------

static void stem_of(const char* path, char* out, size_t cap) {
    const char* base = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    snprintf(out, cap, "%s", base);
    char* dot = strrchr(out, '.');
    if (dot) *dot = '\0';
    for (char* c = out; *c; c++)
        if (!isalnum((unsigned char)*c) && *c != '_') *c = '_';
}

static void unique_name(const MtlxGraph* g, const char* want, char* out, size_t cap) {
    snprintf(out, cap, "%s", want);
    for (int k = 1; mtlx_find_node(g, out) >= 0 && k < 1000; k++) snprintf(out, cap, "%s_%d", want, k);
}

// The image node of a texture (shared by inputs with the same texture and type), through place2d when it has a UV
// transform. Returns the node feeding an input of `type` (an extract / convert after the image when needed), -1.
static int texture_nodes(MtlxGraph* g, const IoTexture* t, const char* type, bool normal) {
    char stem[64], name[MTLX_NAME_LEN];
    stem_of(t->path, stem, sizeof stem);
    if (!stem[0]) snprintf(stem, sizeof stem, "image");
    // The image's own type: a color for color inputs and channels, a float for a float input fed by the color
    // (MaterialX's float image reads the first channel), a vector3 for the normal map.
    const char* itype = normal ? "vector3" : t->channel == 3 ? "color4" : t->channel >= 0 ? "color3"
                      : strcmp(type, "float") == 0 ? "float" : strcmp(type, "color3") == 0 ? "color3" : "color3";
    // the alpha fed into a color input (opacity): a float image, then convert
    bool to_color = strcmp(type, "color3") == 0 && (t->channel == 3 || (t->channel >= 0 && t->channel < 3));
    if (strcmp(type, "color3") == 0 && t->channel < 0) itype = "color3";
    int img = -1;
    for (int i = 0; i < g->n; i++) {
        const MtlxNode* n = &g->nodes[i];
        const MtlxIn* f = mtlx_input(n, "file");
        if (strcmp(n->cat, "image") == 0 && strcmp(n->type, itype) == 0 && f && strcmp(f->str, t->udim[0] ? t->udim : t->path) == 0 &&
            (f->colorspace[0] != 0) == !t->non_color) {
            img = i;
            break;
        }
    }
    if (img < 0) {
        snprintf(name, sizeof name, "%s_%s", stem, itype);
        char un[MTLX_NAME_LEN];
        unique_name(g, name, un, sizeof un);
        img = mtlx_add_node(g, "image", un, itype);
        if (img < 0) return -1;
        MtlxNode* n = &g->nodes[img];
        MtlxIn* f = mtlx_set_input(n, "file", "filename");
        if (f) {
            snprintf(f->str, sizeof f->str, "%s", t->udim[0] ? t->udim : t->path);
            if (!t->non_color) snprintf(f->colorspace, sizeof f->colorspace, "srgb_texture");
        }
        const char* addr = t->extension == IMAGE_EXT_EXTEND ? "clamp" : t->extension == IMAGE_EXT_MIRROR ? "mirror"
                         : t->extension == IMAGE_EXT_CLIP ? "constant" : "periodic";
        MtlxIn* ua = mtlx_set_input(n, "uaddressmode", "string");
        MtlxIn* va = mtlx_set_input(n, "vaddressmode", "string");
        if (ua) snprintf(ua->str, sizeof ua->str, "%s", addr);
        if (va) snprintf(va->str, sizeof va->str, "%s", addr);
        if (t->closest) {
            MtlxIn* ft = mtlx_set_input(n, "filtertype", "string");
            if (ft) snprintf(ft->str, sizeof ft->str, "closest");
        }
        bool identity = t->offset[0] == 0 && t->offset[1] == 0 && t->scale[0] == 1 && t->scale[1] == 1 && t->rotation == 0;
        if (!identity) {
            // place2d (operation order SRT): out = rotate(texcoord / scale) - offset; Tlender's Mapping is
            // R * S * uv + offset, so scale and offset are inverted, the angle in degrees.
            unique_name(g, "place2d", un, sizeof un);
            int tc = -1, pl = mtlx_add_node(g, "place2d", un, "vector2");
            if (pl < 0) return -1;
            unique_name(g, "texcoord", un, sizeof un);
            tc = mtlx_add_node(g, "texcoord", un, "vector2");
            if (tc < 0) return -1;
            MtlxNode* p = &g->nodes[pl];
            float sc[2] = { t->scale[0] != 0 ? 1.0f / t->scale[0] : 1.0f, t->scale[1] != 0 ? 1.0f / t->scale[1] : 1.0f };
            float of[2] = { -t->offset[0], -t->offset[1] };
            float rot = t->rotation * 180.0f / 3.14159265358979f;
            set_link(p, "texcoord", "vector2", tc);
            set_value(p, "scale", "vector2", sc);
            set_value(p, "offset", "vector2", of);
            set_value(p, "rotate", "float", &rot);
            set_link(&g->nodes[img], "texcoord", "vector2", pl);
        }
    }
    int out = img;
    if (t->channel >= 0 && !normal) { // one channel: extract
        char un[MTLX_NAME_LEN];
        snprintf(name, sizeof name, "%s_ch%d", stem, t->channel);
        unique_name(g, name, un, sizeof un);
        int ex = mtlx_add_node(g, "extract", un, "float");
        if (ex < 0) return -1;
        set_link(&g->nodes[ex], "in", itype, img);
        float idx = (float)t->channel;
        set_value(&g->nodes[ex], "index", "integer", &idx);
        out = ex;
    }
    if (to_color && out != img) { // a channel into a color input (opacity): convert
        char un[MTLX_NAME_LEN];
        unique_name(g, "convert", un, sizeof un);
        int cv = mtlx_add_node(g, "convert", un, "color3");
        if (cv < 0) return -1;
        set_link(&g->nodes[cv], "in", "float", out);
        out = cv;
    }
    return out;
}

static bool graph_from_material(const Material* m, MtlxModel model, MtlxGraph* g, bool* approximated);

bool mtlx_graph_from_material(const Material* m, MtlxModel model, MtlxGraph* g, bool* approximated) {
    NodeTree* flat = NULL; // MaterialX gets the node groups expanded
    Material seen = *m;
    seen.tree = m->tree ? (NodeTree*)shgroup_view(m->tree, &flat) : NULL;
    bool ok = graph_from_material(&seen, model, g, approximated);
    free(flat);
    return ok;
}

static bool graph_from_material(const Material* m, MtlxModel model, MtlxGraph* g, bool* approximated) {
    mtlx_graph_init(g);
    snprintf(g->name, sizeof g->name, "%s", m->name);
    bool approx = false;
    const MtlxModelDef* md = model_def((int)model);
    if (!md) return false;
    IoPbr p;
    io_pbr_from_material(m, &p);
    approx |= p.approximated;
    const NodeTree* t = m->tree;
    int bsdf = t ? nodetree_surface_principled(t) : -1;
    char sname[MTLX_NAME_LEN];
    snprintf(sname, sizeof sname, "SR_%s", m->name);
    for (char* c = sname; *c; c++)
        if (!isalnum((unsigned char)*c) && *c != '_') *c = '_';
    int sh = mtlx_add_node(g, md->cat, sname, "surfaceshader");
    if (sh < 0) return false;
    g->surface = sh;
    if (md->weight[0]) {
        float one = 1.0f;
        set_value(&g->nodes[sh], md->weight, "float", &one);
    }
    for (int i = 0; i < md->count; i++) {
        const MtlxParam* pr = &md->params[i];
        int sock = principled_sock(pr->sock);
        float v[4] = { 0, 0, 0, 1 };
        if (bsdf >= 0 && sock >= 0) memcpy(v, t->nodes[bsdf].in[sock], sizeof v);
        else if (strcmp(pr->sock, "Base Color") == 0) memcpy(v, p.base_color, 3 * sizeof(float));
        else
            for (int k = 0; k < 3; k++) v[k] = pr->def[k] / (pr->scale != 0 ? pr->scale : 1.0f);
        if (strcmp(pr->type, "color3") == 0 && strcmp(pr->sock, "Alpha") == 0) v[1] = v[2] = v[0];
        float w[3] = { v[0] * pr->scale, v[1] * pr->scale, v[2] * pr->scale };
        IoTexture* tex = pbr_tex(&p, pr->sock);
        if (tex && tex->path[0]) {
            int src = texture_nodes(g, tex, pr->type, false);
            if (src >= 0) {
                set_link(&g->nodes[sh], pr->in, pr->type, src);
                if (pr->scale != 1.0f) approx = true;
                continue;
            }
        }
        if (bsdf >= 0 && sock >= 0 && !tex && nodetree_input_link(t, bsdf, sock) >= 0) approx = true; // other links
        set_value(&g->nodes[sh], pr->in, pr->type, w);
    }
    if (model == MTLX_OPEN_PBR && bsdf >= 0) {
        int tk = principled_sock("Thin Film Thickness"), ar = principled_sock("Anisotropic Rotation");
        float w = tk >= 0 && t->nodes[bsdf].in[tk][0] > 0.0f ? 1.0f : 0.0f;
        set_value(&g->nodes[sh], "thin_film_weight", "float", &w);
        if (ar >= 0 && (t->nodes[bsdf].in[ar][0] != 0.0f || nodetree_input_link(t, bsdf, ar) >= 0)) approx = true;
    }
    if (p.normal_tex.path[0]) {
        int img = texture_nodes(g, &p.normal_tex, "vector3", true);
        if (img >= 0) {
            char un[MTLX_NAME_LEN];
            unique_name(g, "normalmap", un, sizeof un);
            int nm = mtlx_add_node(g, "normalmap", un, "vector3");
            if (nm >= 0) {
                set_link(&g->nodes[nm], "in", "vector3", img);
                set_value(&g->nodes[nm], "scale", "float", &p.normal_strength);
                set_link(&g->nodes[sh], md->normal, "vector3", nm);
            }
        }
    }
    if (bsdf >= 0) {
        int cn = principled_sock("Coat Normal");
        if (cn >= 0 && nodetree_input_link(t, bsdf, cn) >= 0) approx = true;
    }
    if (approximated) *approximated = approx;
    return true;
}

// --- Graph -> material ----------------------------------------------------------------------------------------------

// The texture an input is connected to (through convert / extract / normalmap / place2d). False when the chain is
// not one of those (the input then keeps its value).
static bool trace_input(const MtlxGraph* g, int node, const char* base_dir, IoTexture* t, float* strength) {
    io_texture_default(t);
    int channel = -1;
    for (int depth = 0; node >= 0 && node < g->n && depth < 8; depth++) {
        const MtlxNode* n = &g->nodes[node];
        if (strcmp(n->cat, "convert") == 0 || strcmp(n->cat, "dot") == 0) {
            const MtlxIn* in = mtlx_input(n, "in");
            node = in ? in->node : -1;
            continue;
        }
        if (strcmp(n->cat, "extract") == 0) {
            const MtlxIn* ix = mtlx_input(n, "index");
            channel = ix && ix->nv ? (int)ix->v[0] : 0;
            const MtlxIn* in = mtlx_input(n, "in");
            node = in ? in->node : -1;
            continue;
        }
        if (strcmp(n->cat, "normalmap") == 0) {
            const MtlxIn* sc = mtlx_input(n, "scale");
            if (strength) *strength = sc && sc->nv ? sc->v[0] : 1.0f;
            const MtlxIn* in = mtlx_input(n, "in");
            node = in ? in->node : -1;
            continue;
        }
        if (strcmp(n->cat, "image") != 0 && strcmp(n->cat, "tiledimage") != 0) return false;
        const MtlxIn* f = mtlx_input(n, "file");
        if (!f || !f->str[0]) return false;
        char abs[TL_IMAGE_PATH_LEN];
        io_resolve_path(base_dir && base_dir[0] ? base_dir : ".", f->str, abs, sizeof abs);
        if (strstr(abs, "<UDIM>")) {
            snprintf(t->udim, sizeof t->udim, "%s", abs);
            char first[TL_IMAGE_PATH_LEN];
            const char* u = strstr(abs, "<UDIM>");
            snprintf(first, sizeof first, "%.*s1001%s", (int)(u - abs), abs, u + 6);
            snprintf(t->path, sizeof t->path, "%s", first);
        } else snprintf(t->path, sizeof t->path, "%s", abs);
        t->non_color = !strstr(f->colorspace, "srgb");
        t->channel = channel;
        const MtlxIn* ua = mtlx_input(n, "uaddressmode");
        if (ua) {
            t->extension = strcmp(ua->str, "clamp") == 0 ? IMAGE_EXT_EXTEND : strcmp(ua->str, "mirror") == 0 ? IMAGE_EXT_MIRROR
                         : strcmp(ua->str, "constant") == 0 ? IMAGE_EXT_CLIP : IMAGE_EXT_REPEAT;
        }
        const MtlxIn* ft = mtlx_input(n, "filtertype");
        t->closest = ft && strcmp(ft->str, "closest") == 0;
        const MtlxIn* tc = mtlx_input(n, "texcoord");
        if (strcmp(n->cat, "tiledimage") == 0) {
            const MtlxIn* ut = mtlx_input(n, "uvtiling");
            const MtlxIn* uo = mtlx_input(n, "uvoffset");
            if (ut && ut->nv >= 2) t->scale[0] = ut->v[0], t->scale[1] = ut->v[1];
            if (uo && uo->nv >= 2) t->offset[0] = uo->v[0], t->offset[1] = uo->v[1];
        } else if (tc && tc->node >= 0 && strcmp(g->nodes[tc->node].cat, "place2d") == 0) {
            const MtlxNode* p = &g->nodes[tc->node];
            const MtlxIn* sc = mtlx_input(p, "scale");
            const MtlxIn* of = mtlx_input(p, "offset");
            const MtlxIn* ro = mtlx_input(p, "rotate");
            if (sc && sc->nv >= 2) {
                t->scale[0] = sc->v[0] != 0 ? 1.0f / sc->v[0] : 1.0f;
                t->scale[1] = sc->v[1] != 0 ? 1.0f / sc->v[1] : 1.0f;
            }
            if (of && of->nv >= 2) t->offset[0] = -of->v[0], t->offset[1] = -of->v[1];
            if (ro && ro->nv) t->rotation = ro->v[0] * 3.14159265358979f / 180.0f;
        }
        return true;
    }
    return false;
}

// The value of a model input: the document's, else the model's default. Colors read as 3 (a float input into a color
// replicated).
static void param_value(const MtlxNode* sh, const MtlxParam* pr, float out[3]) {
    memcpy(out, pr->def, 3 * sizeof(float));
    const MtlxIn* in = mtlx_input(sh, pr->in);
    if (in && in->nv > 0) {
        for (int k = 0; k < 3; k++) out[k] = in->v[k < in->nv ? k : in->nv - 1];
    }
}

static bool socket_value(const MtlxGraph* g, const MtlxModelDef* md, const char* socket, float out[4]) {
    if (g->surface < 0 || !md) return false;
    const MtlxNode* sh = &g->nodes[g->surface];
    for (int i = 0; i < md->count; i++) {
        const MtlxParam* pr = &md->params[i];
        if (pr->write_only || strcmp(pr->sock, socket) != 0) continue;
        float v[3];
        param_value(sh, pr, v);
        float s = pr->scale != 0 ? pr->scale : 1.0f;
        out[0] = v[0] / s, out[1] = v[1] / s, out[2] = v[2] / s, out[3] = 1.0f;
        if (strcmp(pr->sock, "Base Color") == 0 && md->weight[0]) {
            const MtlxIn* w = mtlx_input(sh, md->weight);
            float wv = w && w->nv ? w->v[0] : 1.0f; // the base weight's default in MaterialX's nodedefs
            for (int k = 0; k < 3; k++) out[k] *= wv;
        }
        if (strcmp(pr->type, "color3") == 0 && strcmp(pr->sock, "Alpha") == 0) out[1] = out[2] = out[0];
        if (strcmp(pr->sock, "Thin Film Thickness") == 0 && strcmp(md->cat, "open_pbr_surface") == 0) {
            const MtlxIn* w = mtlx_input(sh, "thin_film_weight");
            if (!w || !w->nv || w->v[0] <= 0.0f) out[0] = 0.0f; // OpenPBR's film is off by default
        }
        return true;
    }
    return false;
}

bool mtlx_principled_value(const MtlxGraph* g, const char* socket, float out[4]) {
    if (g->surface < 0) return false;
    return socket_value(g, model_def(mtlx_model_of(g->nodes[g->surface].cat)), socket, out);
}

int mtlx_material_from_graph(Scene* s, const MtlxGraph* g, const char* base_dir, char* unknown_shader, size_t cap) {
    if (unknown_shader && cap) unknown_shader[0] = '\0';
    if (g->surface < 0) return -1;
    const MtlxNode* sh = &g->nodes[g->surface];
    const MtlxModelDef* md = model_def(mtlx_model_of(sh->cat));
    if (!md) {
        if (unknown_shader && cap) snprintf(unknown_shader, cap, "%s", sh->cat);
        return -1;
    }
    IoPbr p;
    io_pbr_default(&p);
    snprintf(p.name, sizeof p.name, "%s", g->name[0] ? g->name : sh->name);
    float v[4];
    if (socket_value(g, md, "Base Color", v)) memcpy(p.base_color, v, 3 * sizeof(float));
    if (socket_value(g, md, "Metallic", v)) p.metallic = v[0];
    if (socket_value(g, md, "Roughness", v)) p.roughness = v[0];
    if (socket_value(g, md, "Alpha", v)) p.alpha = v[0];
    p.base_color[3] = p.alpha;
    // Textures of the inputs a PBR description carries; the normal map
    for (int i = 0; i < md->count; i++) {
        const MtlxParam* pr = &md->params[i];
        IoTexture* tex = pbr_tex(&p, pr->sock);
        const MtlxIn* in = mtlx_input(sh, pr->in);
        if (pr->write_only || !tex || !in || in->node < 0) continue;
        IoTexture t;
        if (trace_input(g, in->node, base_dir, &t, NULL)) *tex = t;
    }
    p.alpha_blend = p.alpha < 1.0f || p.alpha_tex.path[0];
    const MtlxIn* nin = mtlx_input(sh, md->normal);
    if (nin && nin->node >= 0) {
        IoTexture t;
        float strength = 1.0f;
        if (trace_input(g, nin->node, base_dir, &t, &strength)) {
            p.normal_tex = t;
            p.normal_tex.non_color = true;
            p.normal_tex.channel = -1;
            p.normal_strength = strength;
        }
    }
    int mi = io_material_from_pbr(s, &p);
    if (mi < 0) return -1;
    // Every socket of the model's table onto the Principled BSDF (the ones a texture drives keep the link)
    NodeTree* t = s->materials[mi].tree;
    int bsdf = t ? nodetree_surface_principled(t) : -1;
    if (bsdf < 0) return mi;
    for (int i = 0; i < md->count; i++) {
        const MtlxParam* pr = &md->params[i];
        if (pr->write_only) continue;
        int sock = principled_sock(pr->sock);
        if (sock < 0 || nodetree_input_link(t, bsdf, sock) >= 0) continue;
        if (!socket_value(g, md, pr->sock, v)) continue;
        int nc = strcmp(pr->type, "float") == 0 || strcmp(pr->sock, "Alpha") == 0 ? 1 : 3;
        for (int k = 0; k < nc; k++) t->nodes[bsdf].in[sock][k] = v[k];
    }
    return mi;
}

// --- XML ------------------------------------------------------------------------------------------------------------

typedef struct XAttr {
    const char* key;
    const char* val;
} XAttr;

typedef struct XEl {
    const char* tag;
    int parent;
    XAttr* attr;
    int nattr;
} XEl;

typedef struct XDoc {
    XEl* el;
    int n, cap;
    char** strs;  // every string allocated
    int ns, scap;
    bool fail;
} XDoc;

static char* xd_str(XDoc* d, const char* s, size_t n) {
    if (d->ns >= d->scap) {
        int cap = d->scap ? d->scap * 2 : 256;
        char** p = realloc(d->strs, sizeof *p * (size_t)cap);
        if (!p) return d->fail = true, NULL;
        d->strs = p;
        d->scap = cap;
    }
    char* out = malloc(n + 1);
    if (!out) return d->fail = true, NULL;
    // entities
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '&') {
            static const struct { const char* e; char c; } ents[] = { { "&amp;", '&' }, { "&lt;", '<' }, { "&gt;", '>' },
                                                                      { "&quot;", '"' }, { "&apos;", '\'' } };
            bool done = false;
            for (size_t k = 0; k < sizeof ents / sizeof ents[0]; k++) {
                size_t l = strlen(ents[k].e);
                if (i + l <= n && strncmp(s + i, ents[k].e, l) == 0) {
                    out[o++] = ents[k].c;
                    i += l - 1;
                    done = true;
                    break;
                }
            }
            if (!done) out[o++] = s[i];
        } else out[o++] = s[i];
    }
    out[o] = '\0';
    d->strs[d->ns++] = out;
    return out;
}

static void xd_free(XDoc* d) {
    for (int i = 0; i < d->n; i++) free(d->el[i].attr);
    free(d->el);
    for (int i = 0; i < d->ns; i++) free(d->strs[i]);
    free(d->strs);
    memset(d, 0, sizeof *d);
}

// Elements and attributes (no text content: MaterialX keeps everything in attributes).
static bool xml_parse(XDoc* d, const char* s, size_t len) {
    memset(d, 0, sizeof *d);
    int stack[256], depth = 0;
    size_t i = 0;
    while (i < len && !d->fail) {
        if (s[i] != '<') {
            i++;
            continue;
        }
        if (i + 4 <= len && strncmp(s + i, "<!--", 4) == 0) {
            const char* e = NULL;
            for (size_t k = i + 4; k + 3 <= len; k++)
                if (strncmp(s + k, "-->", 3) == 0) {
                    e = s + k;
                    break;
                }
            if (!e) return false;
            i = (size_t)(e - s) + 3;
            continue;
        }
        if (i + 1 < len && (s[i + 1] == '?' || s[i + 1] == '!')) {
            while (i < len && s[i] != '>') i++;
            i++;
            continue;
        }
        if (i + 1 < len && s[i + 1] == '/') { // closing tag
            while (i < len && s[i] != '>') i++;
            i++;
            if (depth > 0) depth--;
            continue;
        }
        i++;
        size_t t0 = i;
        while (i < len && (isalnum((unsigned char)s[i]) || s[i] == '_' || s[i] == ':' || s[i] == '-')) i++;
        if (i == t0) return false;
        if (d->n >= d->cap) {
            int cap = d->cap ? d->cap * 2 : 64;
            XEl* e = realloc(d->el, sizeof *e * (size_t)cap);
            if (!e) return false;
            d->el = e;
            d->cap = cap;
        }
        XEl* el = &d->el[d->n];
        memset(el, 0, sizeof *el);
        el->tag = xd_str(d, s + t0, i - t0);
        el->parent = depth > 0 ? stack[depth - 1] : -1;
        int me = d->n++;
        int acap = 0;
        bool self_close = false;
        for (;;) {
            while (i < len && isspace((unsigned char)s[i])) i++;
            if (i >= len) return false;
            if (s[i] == '/') {
                self_close = true;
                while (i < len && s[i] != '>') i++;
                i++;
                break;
            }
            if (s[i] == '>') {
                i++;
                break;
            }
            size_t k0 = i;
            while (i < len && s[i] != '=' && !isspace((unsigned char)s[i]) && s[i] != '>' && s[i] != '/') i++;
            size_t k1 = i;
            while (i < len && isspace((unsigned char)s[i])) i++;
            if (i >= len || s[i] != '=') return false;
            i++;
            while (i < len && isspace((unsigned char)s[i])) i++;
            if (i >= len || (s[i] != '"' && s[i] != '\'')) return false;
            char q = s[i++];
            size_t v0 = i;
            while (i < len && s[i] != q) i++;
            if (i >= len) return false;
            size_t v1 = i++;
            XEl* cur = &d->el[me];
            if (cur->nattr >= acap) {
                acap = acap ? acap * 2 : 8;
                XAttr* a = realloc(cur->attr, sizeof *a * (size_t)acap);
                if (!a) return false;
                cur->attr = a;
            }
            cur->attr[cur->nattr].key = xd_str(d, s + k0, k1 - k0);
            cur->attr[cur->nattr].val = xd_str(d, s + v0, v1 - v0);
            cur->nattr++;
        }
        if (!self_close) {
            if (depth >= 256) return false;
            stack[depth++] = me;
        }
    }
    return !d->fail;
}

static const char* xa(const XEl* e, const char* key) {
    for (int i = 0; i < e->nattr; i++)
        if (strcmp(e->attr[i].key, key) == 0) return e->attr[i].val;
    return NULL;
}

// --- Document -> graphs ---------------------------------------------------------------------------------------------

typedef struct XCtx {
    XDoc* d;
    MtlxGraph* g;
    int* node_of;       // element -> graph node (-1)
    const char* doc_cs; // the document's colorspace
} XCtx;

static bool is_node_el(const XEl* e) {
    static const char* const not_nodes[] = { "input", "output", "nodedef", "nodegraph", "look", "materialassign",
                                            "collection", "geominfo", "propertyset", "variant", "variantset", "token",
                                            "materialx", "typedef", "member", "implementation", "backdrop", "parameter" };
    for (size_t i = 0; i < sizeof not_nodes / sizeof not_nodes[0]; i++)
        if (strcmp(e->tag, not_nodes[i]) == 0) return false;
    return xa(e, "name") != NULL;
}

// The node element named `name` in a scope (the children of `parent`, -1: the document's top level).
static int find_el(const XDoc* d, int parent, const char* name) {
    for (int i = 0; i < d->n; i++)
        if (d->el[i].parent == parent && is_node_el(&d->el[i]) && strcmp(xa(&d->el[i], "name"), name) == 0) return i;
    return -1;
}

static int find_graph_el(const XDoc* d, int parent, const char* name) {
    for (int i = 0; i < d->n; i++)
        if (d->el[i].parent == parent && strcmp(d->el[i].tag, "nodegraph") == 0 && xa(&d->el[i], "name") &&
            strcmp(xa(&d->el[i], "name"), name) == 0)
            return i;
    return -1;
}

// The node element a nodegraph's output points at.
static int graph_output(const XDoc* d, int ng, const char* output) {
    for (int i = 0; i < d->n; i++) {
        const XEl* e = &d->el[i];
        if (e->parent != ng || strcmp(e->tag, "output") != 0) continue;
        if (output && output[0] && (!xa(e, "name") || strcmp(xa(e, "name"), output) != 0)) continue;
        const char* nn = xa(e, "nodename");
        return nn ? find_el(d, ng, nn) : -1;
    }
    return -1;
}

static int parse_floats(const char* s, float* out, int max) {
    int n = 0;
    while (s && *s && n < max) {
        while (*s == ' ' || *s == ',' || *s == '\t') s++;
        if (!*s) break;
        char* end;
        float v = strtof(s, &end);
        if (end == s) {
            if (strncmp(s, "true", 4) == 0) v = 1, end = (char*)s + 4;
            else if (strncmp(s, "false", 5) == 0) v = 0, end = (char*)s + 5;
            else break;
        }
        out[n++] = v;
        s = end;
    }
    return n;
}

static int el_to_node(XCtx* c, int ei, int depth);

static void read_input_el(XCtx* c, int node, const XEl* ie, int scope, int depth) {
    const char* name = xa(ie, "name");
    const char* type = xa(ie, "type");
    if (!name) return;
    MtlxIn* in = mtlx_set_input(&c->g->nodes[node], name, type ? type : "");
    if (!in) return;
    const char* val = xa(ie, "value");
    if (type && (strcmp(type, "filename") == 0 || strcmp(type, "string") == 0)) {
        snprintf(in->str, sizeof in->str, "%s", val ? val : "");
        const char* cs = xa(ie, "colorspace"); // none: the document's (linear), read as data
        snprintf(in->colorspace, sizeof in->colorspace, "%s", cs ? cs : "");
    } else if (val) {
        in->nv = parse_floats(val, in->v, 4);
    }
    const char* nn = xa(ie, "nodename");
    const char* ng = xa(ie, "nodegraph");
    int src = -1;
    if (nn) src = find_el(c->d, scope, nn);
    else if (ng) {
        int gi = find_graph_el(c->d, scope, ng);
        if (gi < 0) gi = find_graph_el(c->d, -1, ng);
        if (gi >= 0) src = graph_output(c->d, gi, xa(ie, "output"));
    }
    if (src >= 0) {
        int n = el_to_node(c, src, depth + 1);
        // the node array may have moved
        MtlxIn* again = (MtlxIn*)mtlx_input(&c->g->nodes[node], name);
        if (again) again->node = n;
    }
}

static int el_to_node(XCtx* c, int ei, int depth) {
    if (depth > 32 || ei < 0) return -1;
    if (c->node_of[ei] >= 0) return c->node_of[ei];
    const XEl* e = &c->d->el[ei];
    int n = mtlx_add_node(c->g, e->tag, xa(e, "name"), xa(e, "type") ? xa(e, "type") : "");
    if (n < 0) return -1;
    c->node_of[ei] = n;
    for (int i = 0; i < c->d->n; i++)
        if (c->d->el[i].parent == ei && strcmp(c->d->el[i].tag, "input") == 0) read_input_el(c, n, &c->d->el[i], e->parent, depth);
    return n;
}

bool mtlx_read_text(const char* text, size_t len, MtlxGraph** graphs, int* count, char* err, size_t err_cap) {
    *graphs = NULL;
    *count = 0;
    XDoc d;
    if (!xml_parse(&d, text, len)) {
        xd_free(&d);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("XML inválido."));
        return false;
    }
    int root = -1;
    for (int i = 0; i < d.n; i++)
        if (d.el[i].parent == -1 && strcmp(d.el[i].tag, "materialx") == 0) root = i;
    if (root < 0) {
        xd_free(&d);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("O arquivo não é um documento MaterialX."));
        return false;
    }
    int nmat = 0;
    for (int i = 0; i < d.n; i++) nmat += d.el[i].parent == root && strcmp(d.el[i].tag, "surfacematerial") == 0;
    MtlxGraph* out = nmat ? calloc((size_t)nmat, sizeof *out) : NULL;
    int* node_of = malloc(sizeof(int) * (size_t)(d.n + 1));
    if ((nmat && !out) || !node_of) {
        free(out);
        free(node_of);
        xd_free(&d);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    int k = 0;
    for (int i = 0; i < d.n; i++) {
        const XEl* e = &d.el[i];
        if (e->parent != root || strcmp(e->tag, "surfacematerial") != 0) continue;
        MtlxGraph* g = &out[k++];
        mtlx_graph_init(g);
        snprintf(g->name, sizeof g->name, "%s", xa(e, "name") ? xa(e, "name") : "Material");
        for (int j = 0; j < d.n; j++) node_of[j] = -1;
        XCtx c = { &d, g, node_of, xa(&d.el[root], "colorspace") };
        // the surfaceshader input of the material (top level, a nodegraph's output)
        for (int j = 0; j < d.n; j++) {
            const XEl* ie = &d.el[j];
            if (ie->parent != i || strcmp(ie->tag, "input") != 0 || !xa(ie, "name") || strcmp(xa(ie, "name"), "surfaceshader") != 0)
                continue;
            int src = -1;
            if (xa(ie, "nodename")) src = find_el(&d, root, xa(ie, "nodename"));
            else if (xa(ie, "nodegraph")) {
                int gi = find_graph_el(&d, root, xa(ie, "nodegraph"));
                if (gi >= 0) src = graph_output(&d, gi, xa(ie, "output"));
            }
            g->surface = el_to_node(&c, src, 0);
        }
    }
    *graphs = out;
    *count = k;
    free(node_of);
    xd_free(&d);
    return true;
}

bool mtlx_read_file(const char* path, MtlxGraph** graphs, int* count, char* err, size_t err_cap) {
    *graphs = NULL;
    *count = 0;
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível abrir %s"), path);
        return false;
    }
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* text = n > 0 && n < (1L << 28) ? malloc((size_t)n + 1) : NULL;
    bool ok = text && fread(text, 1, (size_t)n, f) == (size_t)n;
    fclose(f);
    if (!ok) {
        free(text);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível ler o arquivo."));
        return false;
    }
    text[n] = '\0';
    ok = mtlx_read_text(text, (size_t)n, graphs, count, err, err_cap);
    free(text);
    return ok;
}

// --- Graphs -> document ---------------------------------------------------------------------------------------------

static void x_escape(FILE* f, const char* s) {
    for (; *s; s++) {
        if (*s == '&') fputs("&amp;", f);
        else if (*s == '<') fputs("&lt;", f);
        else if (*s == '>') fputs("&gt;", f);
        else if (*s == '"') fputs("&quot;", f);
        else fputc(*s, f);
    }
}

static void put_number(FILE* f, float v) {
    char b[32];
    for (int prec = 6; prec <= 9; prec++) { // the shortest that reads back the same float
        snprintf(b, sizeof b, "%.*g", prec, (double)v);
        if (strtof(b, NULL) == v) break;
    }
    fputs(b, f);
}

// An image path as the document stores it: relative to its folder when the image is under it, with forward slashes.
static void doc_path(const char* doc_dir, const char* path, char* out, size_t cap) {
    size_t dl = strlen(doc_dir);
    if (dl && strncmp(path, doc_dir, dl) == 0 && (path[dl] == '/' || path[dl] == '\\')) snprintf(out, cap, "%s", path + dl + 1);
    else snprintf(out, cap, "%s", path);
    for (char* c = out; *c; c++)
        if (*c == '\\') *c = '/';
}

static void write_node(FILE* f, const MtlxGraph* g, const MtlxNode* n, const char* doc_dir, const char* prefix) {
    fprintf(f, "  <%s name=\"%s%s\" type=\"%s\">\n", n->cat, prefix, n->name, n->type);
    for (int i = 0; i < n->nin; i++) {
        const MtlxIn* in = &n->in[i];
        fprintf(f, "    <input name=\"%s\" type=\"%s\"", in->name, in->type);
        if (in->node >= 0 && in->node < g->n) {
            fprintf(f, " nodename=\"%s%s\"", prefix, g->nodes[in->node].name);
        } else if (strcmp(in->type, "filename") == 0 || strcmp(in->type, "string") == 0) {
            char p[TL_IMAGE_PATH_LEN];
            if (strcmp(in->type, "filename") == 0) doc_path(doc_dir, in->str, p, sizeof p);
            else snprintf(p, sizeof p, "%s", in->str);
            fputs(" value=\"", f);
            x_escape(f, p);
            fputc('"', f);
            if (in->colorspace[0]) fprintf(f, " colorspace=\"%s\"", in->colorspace);
        } else {
            fputs(" value=\"", f);
            bool integer = strcmp(in->type, "integer") == 0, boolean = strcmp(in->type, "boolean") == 0;
            for (int k = 0; k < in->nv; k++) {
                if (k) fputs(", ", f);
                if (integer) fprintf(f, "%d", (int)in->v[k]);
                else if (boolean) fputs(in->v[k] != 0 ? "true" : "false", f);
                else put_number(f, in->v[k]);
            }
            fputc('"', f);
        }
        fputs(" />\n", f);
    }
    fprintf(f, "  </%s>\n", n->cat);
}

bool mtlx_write_file(const char* path, const MtlxGraph* graphs, int count, char* err, size_t err_cap) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível gravar %s"), path);
        return false;
    }
    char dir[TL_IMAGE_PATH_LEN];
    io_dirname(path, dir, sizeof dir);
    fputs("<?xml version=\"1.0\"?>\n<materialx version=\"1.39\" colorspace=\"lin_rec709\">\n", f);
    for (int gi = 0; gi < count; gi++) {
        const MtlxGraph* g = &graphs[gi];
        if (g->surface < 0) continue;
        // Node names are unique per material; materials after the first get the material's name as a prefix
        char prefix[MTLX_NAME_LEN + 2] = "";
        if (count > 1) {
            snprintf(prefix, sizeof prefix, "%s_", g->name);
            for (char* c = prefix; *c; c++)
                if (!isalnum((unsigned char)*c) && *c != '_') *c = '_';
        }
        fprintf(f, "  <!-- %s -->\n", g->name[0] ? "Tlender" : "");
        for (int i = 0; i < g->n; i++) write_node(f, g, &g->nodes[i], dir, prefix);
        fputs("  <surfacematerial name=\"", f);
        x_escape(f, g->name);
        fprintf(f, "\" type=\"material\">\n    <input name=\"surfaceshader\" type=\"surfaceshader\" nodename=\"%s%s\" />\n  </surfacematerial>\n",
                prefix, g->nodes[g->surface].name);
    }
    fputs("</materialx>\n", f);
    bool ok = !ferror(f);
    if (fclose(f) != 0) ok = false;
    if (!ok && err && err_cap) snprintf(err, err_cap, TR("Não foi possível gravar %s"), path);
    return ok;
}

// --- Scene ----------------------------------------------------------------------------------------------------------

bool mtlx_export_material(const Scene* s, int mi, MtlxModel model, const char* path, bool* approximated, char* err,
                          size_t err_cap) {
    if (mi < 0 || mi >= s->material_count) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Nenhum material."));
        return false;
    }
    MtlxGraph g;
    if (!mtlx_graph_from_material(&s->materials[mi], model, &g, approximated)) {
        mtlx_graph_free(&g);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    bool ok = mtlx_write_file(path, &g, 1, err, err_cap);
    mtlx_graph_free(&g);
    return ok;
}

int mtlx_import_file(Scene* s, const char* path, int* first, char* err, size_t err_cap) {
    MtlxGraph* gs = NULL;
    int n = 0;
    if (first) *first = -1;
    if (!mtlx_read_file(path, &gs, &n, err, err_cap)) return -1;
    char dir[TL_IMAGE_PATH_LEN];
    io_dirname(path, dir, sizeof dir);
    int made = 0;
    char unknown[64] = "";
    for (int i = 0; i < n; i++) {
        char u[64];
        int mi = mtlx_material_from_graph(s, &gs[i], dir, u, sizeof u);
        if (mi < 0) {
            if (u[0]) snprintf(unknown, sizeof unknown, "%s", u);
            continue;
        }
        if (first && *first < 0) *first = mi;
        made++;
    }
    mtlx_graphs_free(gs, n);
    if (!made) {
        if (err && err_cap) {
            if (unknown[0]) snprintf(err, err_cap, TR("Shader MaterialX sem equivalente: %s"), unknown);
            else snprintf(err, err_cap, "%s", TR("Nenhum material no arquivo MaterialX."));
        }
        return -1;
    }
    return made;
}

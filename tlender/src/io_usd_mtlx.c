// MaterialX networks inside USD (plan item P6): the graph of mtlx.h written as UsdShade Shader prims whose info:id is
// the MaterialX nodedef (ND_standard_surface_surfaceshader, ND_image_color3...), the Material's outputs:mtlx:surface
// connected to the surface shader (the render context Hydra and the MaterialX USD plugins read), and read back.
#include <ctype.h>
#include <stdlib.h>
#include <string.h>

#include "io_usd_internal.h"
#include "mtlx.h"

// --- Types ------------------------------------------------------------------------------------------------------------

static const struct { const char* mx; const char* usd; int ut; } TYPES[] = {
    { "float", "float", UT_FLOAT },       { "color3", "color3f", UT_VEC3F }, { "color4", "color4f", UT_VEC4F },
    { "vector2", "float2", UT_VEC2F },    { "vector3", "float3", UT_VEC3F }, { "vector4", "float4", UT_VEC4F },
    { "integer", "int", UT_INT },         { "boolean", "bool", UT_BOOL },    { "filename", "asset", UT_ASSET },
    { "string", "string", UT_STRING },    { "surfaceshader", "token", UT_TOKEN },
};

static int type_index_mx(const char* mx) {
    for (size_t i = 0; i < sizeof TYPES / sizeof TYPES[0]; i++)
        if (strcmp(TYPES[i].mx, mx) == 0) return (int)i;
    return -1;
}

static const char* mx_of_usd(const char* usd, const char* input) {
    if (!usd) return "float";
    if (strcmp(usd, "normal3f") == 0 || strcmp(usd, "vector3f") == 0 || strcmp(usd, "point3f") == 0) return "vector3";
    if (strcmp(usd, "texCoord2f") == 0) return "vector2";
    for (size_t i = 0; i < sizeof TYPES / sizeof TYPES[0]; i++)
        if (strcmp(TYPES[i].usd, usd) == 0) {
            // float3 is MaterialX's vector3 and color3f its color3; a token input is a string
            if (strcmp(usd, "token") == 0) return "string";
            return TYPES[i].mx;
        }
    (void)input;
    return "float";
}

// The nodedef of a node: ND_<category>_<type>, with MaterialX's own names for the few that differ.
static void nodedef_of(const MtlxGraph* g, const MtlxNode* n, char* out, size_t cap) {
    if (strcmp(n->cat, "extract") == 0 || strcmp(n->cat, "convert") == 0) {
        const MtlxIn* in = mtlx_input(n, "in");
        const char* it = in && in->node >= 0 && in->node < g->n ? g->nodes[in->node].type : in ? in->type : "color3";
        if (strcmp(n->cat, "extract") == 0) snprintf(out, cap, "ND_extract_%s", it);
        else snprintf(out, cap, "ND_convert_%s_%s", it, n->type);
        return;
    }
    if (strcmp(n->cat, "normalmap") == 0) {
        snprintf(out, cap, "ND_normalmap_float"); // MaterialX 1.39 (1.38: ND_normalmap)
        return;
    }
    snprintf(out, cap, "ND_%s_%s", n->cat, n->type);
}

static const char* const CATS[] = { "standard_surface", "open_pbr_surface", "UsdPreviewSurface", "tiledimage", "image",
                                    "place2d", "texcoord", "extract", "convert", "normalmap", "dot" };

static bool category_of(const char* id, char* cat, size_t cap) {
    if (strncmp(id, "ND_", 3) != 0) return false;
    id += 3;
    for (size_t i = 0; i < sizeof CATS / sizeof CATS[0]; i++) {
        size_t l = strlen(CATS[i]);
        if (strncmp(id, CATS[i], l) == 0 && (id[l] == '_' || id[l] == '\0')) {
            snprintf(cat, cap, "%s", CATS[i]);
            return true;
        }
    }
    // unknown: everything before the last '_'
    const char* u = strrchr(id, '_');
    snprintf(cat, cap, "%.*s", (int)(u ? u - id : (long)strlen(id)), id);
    return true;
}

// --- Write ------------------------------------------------------------------------------------------------------------

static const char* prim_path(UsdArena* a, const UsdPrim* p, const char* suffix) {
    char buf[2048];
    size_t n = 0;
    const UsdPrim* chain[256];
    int k = 0;
    for (const UsdPrim* q = p; q && q->parent && k < 256; q = q->parent) chain[k++] = q;
    buf[0] = '\0';
    while (k-- > 0 && n < sizeof buf) n += (size_t)snprintf(buf + n, sizeof buf - n, "/%s", chain[k]->name);
    if (suffix && n < sizeof buf) snprintf(buf + n, sizeof buf - n, "%s", suffix);
    return ua_strdup(a, buf);
}

static UsdProp* typed(UsdArena* a, UsdPrim* p, const char* name, const char* type, bool uniform) {
    UsdProp* pr = usd_add_prop(a, p, name);
    if (pr) {
        pr->type_name = ua_strdup(a, type);
        pr->uniform = uniform;
    }
    return pr;
}

bool usd_mtlx_write(UsdArena* a, UsdPrim* mat, const MtlxGraph* g, const char* (*asset)(void* user, const char* path),
                    void* user) {
    if (g->surface < 0) return false;
    UsdPrim** prims = calloc((size_t)g->n + 1, sizeof *prims);
    if (!prims) return false;
    for (int i = 0; i < g->n; i++) {
        char name[MTLX_NAME_LEN + 8];
        snprintf(name, sizeof name, "%s", g->nodes[i].name);
        for (char* c = name; *c; c++)
            if (!isalnum((unsigned char)*c) && *c != '_') *c = '_';
        if (isdigit((unsigned char)name[0])) memmove(name + 1, name, strlen(name) + 1), name[0] = '_';
        for (int k = 1; usd_child(mat, name) && k < 1000; k++) snprintf(name, sizeof name, "%s_%d", g->nodes[i].name, k);
        prims[i] = usd_new_prim(a, mat, name, "Shader", USD_SPEC_DEF);
        if (!prims[i]) {
            free(prims);
            return false;
        }
    }
    for (int i = 0; i < g->n; i++) {
        const MtlxNode* n = &g->nodes[i];
        UsdPrim* p = prims[i];
        char id[96];
        nodedef_of(g, n, id, sizeof id);
        UsdProp* idp = typed(a, p, "info:id", "token", true);
        if (idp) idp->def = usd_v_str(a, UT_TOKEN, id);
        for (int k = 0; k < n->nin; k++) {
            const MtlxIn* in = &n->in[k];
            int ti = type_index_mx(in->type);
            if (ti < 0) continue;
            char pname[80];
            snprintf(pname, sizeof pname, "inputs:%s", in->name);
            UsdProp* pr = typed(a, p, pname, TYPES[ti].usd, false);
            if (!pr) continue;
            if (in->node >= 0 && in->node < g->n) {
                usd_add_target(a, pr, prim_path(a, prims[in->node], ".outputs:out"));
            } else if (TYPES[ti].ut == UT_ASSET) {
                pr->def = usd_v_str(a, UT_ASSET, asset ? asset(user, in->str) : in->str);
                if (in->colorspace[0]) pr->color_space = ua_strdup(a, in->colorspace);
            } else if (TYPES[ti].ut == UT_STRING) {
                pr->type_name = ua_strdup(a, "string");
                pr->def = usd_v_str(a, UT_STRING, in->str);
            } else if (TYPES[ti].ut == UT_INT) {
                int v = (int)in->v[0];
                pr->def = usd_v_int(a, UT_INT, &v);
            } else if (TYPES[ti].ut == UT_BOOL) {
                pr->def = usd_v_bool(a, in->v[0] != 0);
            } else {
                pr->def = usd_v_float(a, TYPES[ti].ut, in->v);
            }
        }
        int to = type_index_mx(n->type);
        typed(a, p, "outputs:out", to >= 0 ? TYPES[to].usd : "token", false);
    }
    UsdProp* out = typed(a, mat, "outputs:mtlx:surface", "token", false);
    if (out) usd_add_target(a, out, prim_path(a, prims[g->surface], ".outputs:out"));
    free(prims);
    return true;
}

// --- Read -------------------------------------------------------------------------------------------------------------

static UsdPrim* prim_of_target(UsdStage* st, const char* target) {
    char path[1024];
    snprintf(path, sizeof path, "%s", target);
    char* dot = strchr(path, '.');
    if (dot) *dot = '\0';
    return usd_find_prim(st, st->root, path);
}

UsdPrim* usd_mtlx_surface(UsdStage* st, UsdPrim* mat) {
    const UsdProp* pr = usd_prop(mat, "outputs:mtlx:surface");
    for (int depth = 0; pr && pr->has_targets && pr->ntargets && depth < 8; depth++) {
        UsdPrim* src = prim_of_target(st, pr->targets[0]);
        if (!src) return NULL;
        if (strcmp(src->type_name, "Shader") == 0) return src;
        const char* dot = strchr(pr->targets[0], '.');
        pr = dot ? usd_prop(src, dot + 1) : NULL; // through a NodeGraph's output
    }
    return NULL;
}

typedef struct RCtx {
    UsdStage* st;
    MtlxGraph* g;
    UsdPrim** seen;
    int* node_of;
    int nseen, cap;
} RCtx;

static int read_node(RCtx* c, UsdPrim* p, int depth) {
    if (!p || depth > 32) return -1;
    for (int i = 0; i < c->nseen; i++)
        if (c->seen[i] == p) return c->node_of[i];
    const UsdProp* idp = usd_prop(p, "info:id");
    const char* id = idp ? usd_value_str(&idp->def, 0) : NULL;
    char cat[48];
    if (!id || !category_of(id, cat, sizeof cat)) return -1;
    const UsdProp* op = usd_prop(p, "outputs:out");
    const char* otype = strncmp(cat, "standard_surface", 16) == 0 || strncmp(cat, "open_pbr_surface", 16) == 0
                            ? "surfaceshader" : op ? mx_of_usd(op->type_name, NULL) : "float";
    if (strcmp(cat, "image") == 0 || strcmp(cat, "tiledimage") == 0) { // the type is the nodedef's suffix
        const char* u = strrchr(id, '_');
        if (u) otype = u + 1;
    }
    int n = mtlx_add_node(c->g, cat, p->name, otype);
    if (n < 0) return -1;
    if (c->nseen >= c->cap) {
        int cap = c->cap ? c->cap * 2 : 16;
        UsdPrim** s = realloc(c->seen, sizeof *s * (size_t)cap);
        int* o = realloc(c->node_of, sizeof *o * (size_t)cap);
        if (s) c->seen = s;
        if (o) c->node_of = o;
        if (!s || !o) return n;
        c->cap = cap;
    }
    c->seen[c->nseen] = p;
    c->node_of[c->nseen++] = n;
    for (int i = 0; i < p->nprops; i++) {
        const UsdProp* pr = p->props[i];
        if (pr->rel || strncmp(pr->name, "inputs:", 7) != 0) continue;
        const char* mxt = mx_of_usd(pr->type_name, pr->name + 7);
        if (pr->type_name && strcmp(pr->type_name, "asset") == 0) mxt = "filename";
        MtlxIn* in = mtlx_set_input(&c->g->nodes[n], pr->name + 7, mxt);
        if (!in) continue;
        if (pr->has_targets && pr->ntargets) {
            UsdPrim* src = prim_of_target(c->st, pr->targets[0]);
            int k = read_node(c, src, depth + 1);
            in = (MtlxIn*)mtlx_input(&c->g->nodes[n], pr->name + 7); // the nodes may have moved
            if (in) in->node = k;
            continue;
        }
        if (strcmp(mxt, "filename") == 0) {
            const char* asset = usd_value_str(&pr->def, 0);
            char abs[1024] = "";
            if (asset && !usd_resolve_asset(c->st, pr->layer, asset, abs, sizeof abs)) snprintf(abs, sizeof abs, "%s", asset);
            snprintf(in->str, sizeof in->str, "%s", abs);
            snprintf(in->colorspace, sizeof in->colorspace, "%s", pr->color_space ? pr->color_space : "");
        } else if (strcmp(mxt, "string") == 0) {
            const char* sv = usd_value_str(&pr->def, 0);
            snprintf(in->str, sizeof in->str, "%s", sv ? sv : "");
        } else {
            in->nv = usd_value_floats(&pr->def, in->v, 4);
        }
    }
    return n;
}

bool usd_mtlx_read(UsdStage* st, UsdPrim* mat, MtlxGraph* g) {
    mtlx_graph_init(g);
    snprintf(g->name, sizeof g->name, "%s", mat->name);
    UsdPrim* sh = usd_mtlx_surface(st, mat);
    if (!sh) return false;
    RCtx c = { st, g, NULL, NULL, 0, 0 };
    g->surface = read_node(&c, sh, 0);
    free(c.seen);
    free(c.node_of);
    return g->surface >= 0;
}

// The built-in library (Blender's Essentials, Unreal's Starter Content): primitives, ready materials and a studio
// HDRI, made in code into a pack in memory at startup. Ids come from the names, and the content is the same every
// run, so favorites and the thumbnail cache keep working across sessions.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "asset_internal.h"
#include "asset_types.h"
#include "fileio.h"
#include "i18n.h"
#include "material.h"
#include "nodes.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "view3d.h"

static char g_tmp_dir[1024];

static AssetId builtin_id(const char* key) {
    char k[128];
    int n = snprintf(k, sizeof k, "tlender-builtin:%s", key);
    return asset_hash128(k, (size_t)n, 0x7465737473ull);
}

static uint8_t* scene_to_bytes(const Scene* s, size_t* n) {
    char tmp[1100];
    static int counter;
    snprintf(tmp, sizeof tmp, "%s/builtin_%d.tlend", g_tmp_dir[0] ? g_tmp_dir : ".", ++counter);
    View3D v;
    view3d_init(&v);
    char err[160];
    if (!scene_save_file(s, &v, tmp, err, sizeof err)) return NULL;
    FILE* f = tl_fopen(tmp, "rb");
    uint8_t* d = NULL;
    if (f) {
        fseek(f, 0, SEEK_END);
        long len = ftell(f);
        fseek(f, 0, SEEK_SET);
        d = len > 0 ? malloc((size_t)len) : NULL;
        if (d && fread(d, 1, (size_t)len, f) != (size_t)len) {
            free(d);
            d = NULL;
        }
        if (d) *n = (size_t)len;
        fclose(f);
    }
    tl_remove_file(tmp);
    return d;
}

static void put(AssetPack* p, const char* key, const char* type, const char* name, const char* catalog, const char* tags,
                const char* file, const uint8_t* data, size_t n, bool compress) {
    int a = asset_pack_add_asset(p, builtin_id(key), type, name);
    if (a < 0) return;
    asset_pack_set_str(p, a, &p->assets[a].catalog, catalog);
    asset_pack_set_str(p, a, &p->assets[a].tags, tags);
    asset_pack_set_str(p, a, &p->assets[a].author, "Tlender");
    asset_pack_add_file(p, a, file, data, n, compress);
    p->assets[a].created = p->assets[a].modified = 1792800000; // fixed: the content (and its stamp) never changes
}

static int input_of(const NodeTree* t, int node, const char* name) {
    const NodeDef* d = node_def(t->nodes[node].type);
    for (int i = 0; d && i < d->nin; i++)
        if (!strcmp(d->in[i].name, name)) return i;
    return -1;
}

static void set_in(NodeTree* t, int node, const char* name, float a, float b, float c, float d) {
    int i = input_of(t, node, name);
    if (i < 0) return;
    float* v = t->nodes[node].in[i];
    v[0] = a;
    v[1] = b;
    v[2] = c;
    v[3] = d;
}

typedef struct MatPreset {
    const char* key;
    const char* name; // msgid
    const char* tags;
    float color[3], metallic, roughness, transmission, ior, coat, emission;
    int procedural; // 0 none, 1 noise (concrete), 2 checker, 3 voronoi (stone)
} MatPreset;

static const MatPreset MATS[] = {
    { "plastic-red", N_("Plástico vermelho"), "plastic,dielectric", { 0.6f, 0.04f, 0.03f }, 0, 0.35f, 0, 1.5f, 0, 0, 0 },
    { "plastic-white", N_("Plástico branco"), "plastic,dielectric", { 0.8f, 0.8f, 0.8f }, 0, 0.4f, 0, 1.5f, 0, 0, 0 },
    { "rubber", N_("Borracha"), "rubber,dielectric", { 0.03f, 0.03f, 0.03f }, 0, 0.85f, 0, 1.5f, 0, 0, 0 },
    { "gold", N_("Ouro"), "metal", { 1.0f, 0.766f, 0.336f }, 1, 0.2f, 0, 1.5f, 0, 0, 0 },
    { "silver", N_("Prata"), "metal", { 0.972f, 0.960f, 0.915f }, 1, 0.15f, 0, 1.5f, 0, 0, 0 },
    { "copper", N_("Cobre"), "metal", { 0.955f, 0.638f, 0.538f }, 1, 0.3f, 0, 1.5f, 0, 0, 0 },
    { "steel-brushed", N_("Aço escovado"), "metal", { 0.56f, 0.57f, 0.58f }, 1, 0.45f, 0, 1.5f, 0, 0, 0 },
    { "glass", N_("Vidro"), "glass,transparent", { 1.0f, 1.0f, 1.0f }, 0, 0.0f, 1, 1.45f, 0, 0, 0 },
    { "car-paint", N_("Pintura automotiva"), "paint,coat", { 0.05f, 0.12f, 0.45f }, 0.6f, 0.4f, 0, 1.5f, 1, 0, 0 },
    { "ceramic", N_("Cerâmica"), "ceramic,coat", { 0.9f, 0.88f, 0.84f }, 0, 0.3f, 0, 1.5f, 0.5f, 0, 0 },
    { "emission", N_("Emissão"), "light,emission", { 1.0f, 0.9f, 0.7f }, 0, 0.5f, 0, 1.5f, 0, 10, 0 },
    { "concrete", N_("Concreto"), "procedural,stone", { 0.5f, 0.5f, 0.5f }, 0, 0.85f, 0, 1.5f, 0, 0, 1 },
    { "checker", N_("Xadrez"), "procedural,grid", { 0.8f, 0.8f, 0.8f }, 0, 0.5f, 0, 1.5f, 0, 0, 2 },
    { "stone", N_("Pedra"), "procedural,stone", { 0.4f, 0.38f, 0.35f }, 0, 0.75f, 0, 1.5f, 0, 0, 3 },
};

static int add_node(NodeTree* t, const char* idname, float x, float y) {
    const NodeDef* d = node_def_by_idname(idname);
    return d ? nodetree_add_node(t, d->type, x, y) : -1;
}

static void build_material(Material* m, const MatPreset* p) {
    NodeTree* t = m->tree;
    int pr = nodetree_surface_principled(t);
    if (pr < 0) return;
    set_in(t, pr, "Base Color", p->color[0], p->color[1], p->color[2], 1);
    set_in(t, pr, "Metallic", p->metallic, 0, 0, 0);
    set_in(t, pr, "Roughness", p->roughness, 0, 0, 0);
    set_in(t, pr, "IOR", p->ior, 0, 0, 0);
    set_in(t, pr, "Transmission Weight", p->transmission, 0, 0, 0);
    set_in(t, pr, "Coat Weight", p->coat, 0, 0, 0);
    if (p->emission > 0) {
        set_in(t, pr, "Emission Color", p->color[0], p->color[1], p->color[2], 1);
        set_in(t, pr, "Emission Strength", p->emission, 0, 0, 0);
    }
    float x = t->nodes[pr].x - 420.0f, y = t->nodes[pr].y;
    int base = input_of(t, pr, "Base Color");
    if (p->procedural == 2) {
        int c = add_node(t, "ShaderNodeTexChecker", x, y);
        if (c >= 0) {
            set_in(t, c, "Color1", 0.8f, 0.8f, 0.8f, 1);
            set_in(t, c, "Color2", 0.15f, 0.15f, 0.15f, 1);
            set_in(t, c, "Scale", 8.0f, 0, 0, 0);
            nodetree_link(t, c, 0, pr, base);
        }
        return;
    }
    if (p->procedural == 1 || p->procedural == 3) {
        int tex = add_node(t, p->procedural == 1 ? "ShaderNodeTexNoise" : "ShaderNodeTexVoronoi", x - 260.0f, y);
        int ramp = add_node(t, "ShaderNodeValToRGB", x, y);
        if (tex < 0 || ramp < 0) return;
        set_in(t, tex, "Scale", p->procedural == 1 ? 12.0f : 6.0f, 0, 0, 0);
        if (p->procedural == 1) set_in(t, tex, "Detail", 6.0f, 0, 0, 0);
        Node* r = &t->nodes[ramp];
        r->ramp_count = 2;
        float a = p->procedural == 1 ? 0.32f : 0.22f, b = p->procedural == 1 ? 0.62f : 0.55f;
        float s0[5] = { 0.3f, p->color[0] * a, p->color[1] * a, p->color[2] * a, 1 };
        float s1[5] = { 0.75f, p->color[0] * b * 2, p->color[1] * b * 2, p->color[2] * b * 2, 1 };
        memcpy(r->ramp[0], s0, sizeof s0);
        memcpy(r->ramp[1], s1, sizeof s1);
        nodetree_link(t, tex, 0, ramp, 0); // Fac / Distance
        nodetree_link(t, ramp, 0, pr, base);
    }
}

// A studio environment as a Radiance .hdr (flat RGBE): a soft sky, a horizon and a warm key light.
static uint8_t* studio_hdr(size_t* n) {
    const int W = 256, H = 128;
    char head[128];
    int hn = snprintf(head, sizeof head, "#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n", H, W);
    size_t total = (size_t)hn + (size_t)W * H * 4;
    uint8_t* d = malloc(total);
    if (!d) return NULL;
    memcpy(d, head, (size_t)hn);
    uint8_t* px = d + hn;
    for (int y = 0; y < H; y++) {
        float lat = (0.5f - (y + 0.5f) / H) * 3.14159265f; // +up
        for (int x = 0; x < W; x++) {
            float lon = ((x + 0.5f) / W) * 6.2831853f;
            float up = sinf(lat);
            float c[3];
            if (up > 0) {
                for (int k = 0; k < 3; k++) c[k] = (k == 2 ? 0.95f : 0.8f) * (0.6f + 0.6f * up);
            } else {
                for (int k = 0; k < 3; k++) c[k] = 0.18f * (1.0f + up * 0.5f);
            }
            // the key light: a bright disc 35 degrees up
            float dx = cosf(lat) * cosf(lon), dy = cosf(lat) * sinf(lon), dz = up;
            float lx = cosf(0.61f) * cosf(0.8f), ly = cosf(0.61f) * sinf(0.8f), lz = sinf(0.61f);
            float dot = dx * lx + dy * ly + dz * lz;
            if (dot > 0.985f) {
                c[0] += 30.0f;
                c[1] += 27.0f;
                c[2] += 22.0f;
            }
            float m = fmaxf(c[0], fmaxf(c[1], c[2]));
            uint8_t* o = px + ((size_t)y * W + x) * 4;
            if (m < 1e-32f) {
                o[0] = o[1] = o[2] = o[3] = 0;
                continue;
            }
            int e;
            float f = frexpf(m, &e) * 256.0f / m;
            for (int k = 0; k < 3; k++) o[k] = (uint8_t)fminf(c[k] * f, 255.0f);
            o[3] = (uint8_t)(e + 128);
        }
    }
    *n = total;
    return d;
}

AssetPack* asset_builtin_pack_in(const char* tmp_dir) {
    snprintf(g_tmp_dir, sizeof g_tmp_dir, "%s", tmp_dir ? tmp_dir : "");
    if (g_tmp_dir[0]) tl_make_dirs(g_tmp_dir);
    AssetPack* p = asset_pack_new_memory();
    if (!p) return NULL;
    // Primitives (Blender's defaults)
    static const struct { int prim; const char* key; } prims[] = {
        { PRIM_CUBE, "cube" }, { PRIM_UV_SPHERE, "uv-sphere" }, { PRIM_ICO_SPHERE, "ico-sphere" }, { PRIM_CYLINDER, "cylinder" },
        { PRIM_CONE, "cone" }, { PRIM_TORUS, "torus" }, { PRIM_PLANE, "plane" },
    };
    const char* prim_cat = N_("Primitivas");
    for (size_t i = 0; i < sizeof prims / sizeof prims[0]; i++) {
        Scene s;
        scene_init_empty(&s);
        int o = scene_add_primitive(&s, (PrimitiveType)prims[i].prim, v3(0, 0, 0));
        if (o >= 0) {
            size_t n;
            uint8_t* d = scene_to_bytes(&s, &n);
            if (d) put(p, prims[i].key, ASSET_TYPE_OBJECT, s.objects[o].name, TR(prim_cat), "primitive,mesh", "scene.tlend", d, n, true);
            free(d);
        }
        scene_clear(&s);
    }
    // Materials
    for (size_t i = 0; i < sizeof MATS / sizeof MATS[0]; i++) {
        Scene s;
        scene_init_empty(&s);
        int mi = scene_add_material(&s, TR(MATS[i].name));
        if (mi >= 0) {
            build_material(&s.materials[mi], &MATS[i]);
            size_t n;
            uint8_t* d = scene_to_bytes(&s, &n);
            const char* cat = MATS[i].procedural ? N_("Materiais/Procedurais")
                                                 : (MATS[i].metallic >= 1 ? N_("Materiais/Metais") : N_("Materiais/Básicos"));
            if (d) put(p, MATS[i].key, ASSET_TYPE_MATERIAL, TR(MATS[i].name), TR(cat), MATS[i].tags, "material.tlend", d, n, true);
            free(d);
        }
        scene_clear(&s);
    }
    // Environment
    size_t hn;
    uint8_t* hdr = studio_hdr(&hn);
    if (hdr) put(p, "studio-hdri", ASSET_TYPE_HDRI, TR("Estúdio suave"), TR("Ambientes"), "hdri,studio", "studio.hdr", hdr, hn, true);
    free(hdr);
    char err[160];
    asset_pack_commit(p, err, sizeof err);
    p->writable = false; // read-only from now on
    return p;
}

// USD export (io_usd.h): the scene as a USD layer like Blender's exporter writes it — a "/root" Xform, one Xform per
// object (translate/rotateXYZ/scale ops, or a matrix when they cannot hold it) with its data prim under it (Mesh,
// Camera, UsdLux light, Skeleton), materials as UsdPreviewSurface networks in "/root/_materials", skinned meshes with
// UsdSkel bindings and the animation sampled on every frame (layers, AnimGraph, constraints and drivers baked into
// the samples). Written as usdc (crate), usda (text) or usdz (the crate and its textures in a package).
#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "image.h"
#include "io_usd_internal.h"
#include "platform.h"
#include "rig.h"
#include "shapekey.h"
#include "usd_layers.h"
#include "mtlx.h"
#include "mesh_attr.h"
#include "particles.h"
#include "usd_cache.h"

typedef struct ExTex {
    char src[TL_IMAGE_PATH_LEN]; // the image file
    char asset[TL_IMAGE_PATH_LEN]; // what the file names it
    char zip_name[TL_IMAGE_PATH_LEN]; // usdz: its entry
} ExTex;

// A SkelAnimation that carries blend shape weights: its channels (a mesh object and one of its shape keys, by token).
typedef struct BsAnim {
    UsdPrim* anim;
    int n, cap;
    int* obj;
    int* key;
    const char** name;
} BsAnim;

typedef struct Exp {
    Scene* s;
    const IoExportOptions* opt;
    IoReport* rep;
    UsdStage st;
    UsdArena* a;
    UsdLayer* L;
    UsdPrim* root;
    int kind;               // 0 usdc, 1 usda, 2 usdz
    char path[1024];        // the file written
    bool* mask;
    int* usd_parent;        // the exported object each object's prim sits under (-1: /root)
    UsdPrim** xf;           // per object: its Xform prim
    UsdPrim** data;         // and its data prim
    int* skin_arm;          // mesh objects: the armature object they are skinned to (-1)
    mat4 conv;              // Tlender -> the file's axes and scale (applied to the root prims)
    int f0, f1, step, nframes;
    bool anim;
    mat4* local;            // [object][frame]: the local matrix of each object's prim
    UsdPrim* mats_scope;
    const char** mat_path;  // per scene material: its prim path (NULL: not written)
    ExTex* tex;
    int ntex, texcap;
    UsdPrim** skel_anim;    // per armature object: its SkelAnimation when blend shapes need one before sampling
    BsAnim* bs;             // the SkelAnimations with blend shape channels
    int nbs, bscap;
    int unweighted, approx_materials, ellipses, missing_images, sheared;
    char err[256];
    const UsdExportHooks* hooks; // usd_export_ex (usd_layers.c), NULL
    UsdPrim** shared_mesh;       // M6c: per mesh slot, the Mesh prim written for it (objects sharing a mesh reference it)
    int instances;
    UsdPrim** part_prim;         // S41: per object, the Points prim of its particles (NULL)
} Exp;

// --- Names ---------------------------------------------------------------------------------------------------------

// A valid USD identifier from a name (letters, digits, '_'; not starting with a digit).
static void usd_identifier(const char* name, char* out, size_t cap) {
    size_t n = 0;
    if (!name || !name[0]) name = "_";
    if (isdigit((unsigned char)name[0]) && n + 1 < cap) out[n++] = '_';
    for (const char* c = name; *c && n + 1 < cap; c++) {
        unsigned char u = (unsigned char)*c;
        out[n++] = (isalnum(u) || u == '_') && u < 0x80 ? (char)u : '_';
    }
    out[n] = '\0';
}

// The identifier of name, unique among parent's children.
static const char* child_name(Exp* e, UsdPrim* parent, const char* name) {
    char base[256], buf[280];
    usd_identifier(name, base, sizeof base);
    snprintf(buf, sizeof buf, "%s", base);
    for (int k = 1; usd_child(parent, buf); k++) snprintf(buf, sizeof buf, "%s_%d", base, k);
    return ua_strdup(e->a, buf);
}

// --- Property helpers ----------------------------------------------------------------------------------------------

static UsdProp* attr(Exp* e, UsdPrim* p, const char* name, const char* type) {
    UsdProp* pr = usd_add_prop(e->a, p, name);
    if (pr) pr->type_name = ua_strdup(e->a, type);
    return pr;
}

static void set_float(Exp* e, UsdPrim* p, const char* name, float v) {
    UsdProp* pr = attr(e, p, name, "float");
    if (pr) pr->def = usd_v_float(e->a, UT_FLOAT, &v);
}

static void set_floats(Exp* e, UsdPrim* p, const char* name, const char* type, int ut, const float* v) {
    UsdProp* pr = attr(e, p, name, type);
    if (pr) pr->def = usd_v_float(e->a, ut, v);
}

static void set_bool(Exp* e, UsdPrim* p, const char* name, bool v, bool uniform) {
    UsdProp* pr = attr(e, p, name, "bool");
    if (pr) {
        pr->def = usd_v_bool(e->a, v);
        pr->uniform = uniform;
    }
}

static void set_token(Exp* e, UsdPrim* p, const char* name, const char* v, bool uniform) {
    UsdProp* pr = attr(e, p, name, "token");
    if (pr) {
        pr->def = usd_v_str(e->a, UT_TOKEN, v);
        pr->uniform = uniform;
    }
}

static void set_string(Exp* e, UsdPrim* p, const char* name, const char* v, bool custom) {
    UsdProp* pr = attr(e, p, name, "string");
    if (pr) {
        pr->def = usd_v_str(e->a, UT_STRING, v);
        pr->custom = custom;
    }
}

static void connect(Exp* e, UsdPrim* p, const char* name, const char* type, const char* target) {
    UsdProp* pr = attr(e, p, name, type);
    if (pr) usd_add_target(e->a, pr, target);
}

static void rel(Exp* e, UsdPrim* p, const char* name, const char* target) {
    UsdProp* pr = usd_add_prop(e->a, p, name);
    if (!pr) return;
    pr->rel = true;
    usd_add_target(e->a, pr, target);
}

static const char* path_of(Exp* e, const UsdPrim* p) {
    char buf[2048];
    size_t n = 0;
    const UsdPrim* chain[256];
    int k = 0;
    for (const UsdPrim* q = p; q && q->parent && k < 256; q = q->parent) chain[k++] = q;
    buf[0] = '\0';
    while (k-- > 0 && n < sizeof buf) n += (size_t)snprintf(buf + n, sizeof buf - n, "/%s", chain[k]->name);
    return ua_strdup(e->a, buf);
}

static const char* sub_path(Exp* e, const UsdPrim* p, const char* suffix) {
    char buf[2048];
    snprintf(buf, sizeof buf, "%s%s", path_of(e, p), suffix);
    return ua_strdup(e->a, buf);
}

// --- Materials -----------------------------------------------------------------------------------------------------

static const char* texture_asset(Exp* e, const char* image) {
    for (int i = 0; i < e->ntex; i++)
        if (strcmp(e->tex[i].src, image) == 0) return e->tex[i].asset;
    if (e->ntex >= e->texcap) {
        int cap = e->texcap ? e->texcap * 2 : 8;
        ExTex* n = realloc(e->tex, sizeof *n * (size_t)cap);
        if (!n) return image;
        e->tex = n;
        e->texcap = cap;
    }
    ExTex* t = &e->tex[e->ntex++];
    memset(t, 0, sizeof *t);
    snprintf(t->src, sizeof t->src, "%s", image);
    const char* base = image;
    for (const char* c = image; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    FILE* f = image_key_is_tiled(image) ? NULL : tl_fopen(image, "rb"); // UDIM: its tiles are checked when copied
    if (f) fclose(f);
    else if (!image_key_is_tiled(image)) e->missing_images++;
    if (e->kind == 2 && image_key_is_tiled(image)) { // UDIM in the package: textures/<name with <UDIM>>, a file per tile
        int main_tex = e->ntex - 1; // t moves when the array grows
        snprintf(t->asset, sizeof t->asset, "./textures/%s", base); // anchored: Blender looks for the tiles next to it
        const TlImage* ti = image_cache_get(image);
        int ntiles = ti ? ti->tile_count : 0;
        for (int k = 0; k < ntiles; k++) {
            const TlImage* tile = ti->tile[k];
            if (!tile || image_is_generated(tile->path)) continue;
            if (e->ntex >= e->texcap) {
                int cap = e->texcap * 2;
                ExTex* n = realloc(e->tex, sizeof *n * (size_t)cap);
                if (!n) break;
                e->tex = n;
                e->texcap = cap;
            }
            ExTex* x = &e->tex[e->ntex++];
            memset(x, 0, sizeof *x);
            snprintf(x->src, sizeof x->src, "%s", tile->path);
            const char* tb = tile->path;
            for (const char* c = tile->path; *c; c++)
                if (*c == '/' || *c == '\\') tb = c + 1;
            snprintf(x->zip_name, sizeof x->zip_name, "textures/%s", tb);
            snprintf(x->asset, sizeof x->asset, "%s", x->zip_name);
        }
        e->rep->images++;
        return e->tex[main_tex].asset;
    }
    if (e->kind == 2 || e->opt->path_mode == IO_PATH_EMBED) {
        if (e->kind == 2) { // inside the package: textures/<name>, unique
            char name[TL_IMAGE_PATH_LEN];
            snprintf(name, sizeof name, "textures/%s", base);
            for (int k = 1; k < 1000; k++) {
                bool used = false;
                for (int i = 0; i < e->ntex - 1 && !used; i++) used = strcmp(e->tex[i].zip_name, name) == 0;
                if (!used) break;
                snprintf(name, sizeof name, "textures/%d_%s", k, base);
            }
            snprintf(t->zip_name, sizeof t->zip_name, "%s", name);
            snprintf(t->asset, sizeof t->asset, "%s", name);
            e->rep->images++;
            return t->asset;
        }
    }
    char out[TL_IMAGE_PATH_LEN];
    int mode = e->opt->path_mode == IO_PATH_EMBED ? IO_PATH_COPY : e->opt->path_mode;
    if (!io_image_path_for_export(image, e->path, mode, out, sizeof out)) e->missing_images++;
    // Relative paths start with "./" (as Blender writes them)
    bool rel_path = !(out[0] == '/' || out[0] == '\\' || (isalpha((unsigned char)out[0]) && out[1] == ':'));
    snprintf(t->asset, sizeof t->asset, "%s%s", rel_path && strncmp(out, "./", 2) != 0 && strncmp(out, "../", 3) != 0 ? "./" : "", out);
    for (char* c = t->asset; *c; c++)
        if (*c == '\\') *c = '/';
    e->rep->images++;
    return t->asset;
}

typedef struct MatCtx {
    UsdPrim* mat;
    UsdPrim* uvmap;
    UsdPrim* tex_prims[16];
    const IoTexture* tex_keys[16];
    int ntex;
} MatCtx;

static bool same_tex(const IoTexture* a, const IoTexture* b) {
    return strcmp(a->path, b->path) == 0 && a->non_color == b->non_color && a->extension == b->extension &&
           a->offset[0] == b->offset[0] && a->offset[1] == b->offset[1] && a->scale[0] == b->scale[0] &&
           a->scale[1] == b->scale[1] && a->rotation == b->rotation;
}

// The UsdUVTexture of a texture (shared by inputs using the same image), its st from the "uvmap" reader (through a
// UsdTransform2d when the texture has a UV transform). Returns the prim.
static UsdPrim* texture_prim(Exp* e, MatCtx* m, const IoTexture* t, bool normal) {
    for (int i = 0; i < m->ntex; i++)
        if (same_tex(m->tex_keys[i], t)) return m->tex_prims[i];
    if (m->ntex >= 16) return NULL;
    if (!m->uvmap) {
        m->uvmap = usd_new_prim(e->a, m->mat, "uvmap", "Shader", USD_SPEC_DEF);
        set_token(e, m->uvmap, "info:id", "UsdPrimvarReader_float2", true);
        set_string(e, m->uvmap, "inputs:varname", "st", false);
        attr(e, m->uvmap, "outputs:result", "float2");
    }
    const char* base = t->path;
    for (const char* c = t->path; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    char stem[128];
    snprintf(stem, sizeof stem, "%s", base);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    UsdPrim* tp = usd_new_prim(e->a, m->mat, child_name(e, m->mat, stem[0] ? stem : "Image_Texture"), "Shader", USD_SPEC_DEF);
    set_token(e, tp, "info:id", "UsdUVTexture", true);
    UsdProp* fp = attr(e, tp, "inputs:file", "asset");
    if (fp) fp->def = usd_v_str(e->a, UT_ASSET, texture_asset(e, t->udim[0] ? t->udim : t->path));
    set_token(e, tp, "inputs:sourceColorSpace", t->non_color ? "raw" : "sRGB", false);
    const char* wrap = t->extension == IMAGE_EXT_EXTEND ? "clamp" : t->extension == IMAGE_EXT_MIRROR ? "mirror"
                     : t->extension == IMAGE_EXT_CLIP ? "black" : "repeat";
    set_token(e, tp, "inputs:wrapS", wrap, false);
    set_token(e, tp, "inputs:wrapT", wrap, false);
    if (normal) {
        float sc[4] = { 2, 2, 2, 1 }, bi[4] = { -1, -1, -1, 0 };
        set_floats(e, tp, "inputs:scale", "float4", UT_VEC4F, sc);
        set_floats(e, tp, "inputs:bias", "float4", UT_VEC4F, bi);
    }
    bool identity = t->offset[0] == 0 && t->offset[1] == 0 && t->scale[0] == 1 && t->scale[1] == 1 && t->rotation == 0;
    const char* st_src = sub_path(e, m->uvmap, ".outputs:result");
    if (!identity) {
        UsdPrim* x = usd_new_prim(e->a, m->mat, child_name(e, m->mat, "Transform2d"), "Shader", USD_SPEC_DEF);
        set_token(e, x, "info:id", "UsdTransform2d", true);
        connect(e, x, "inputs:in", "float2", st_src);
        set_float(e, x, "inputs:rotation", t->rotation * 180.0f / TL_PI);
        float sc[2] = { t->scale[0], t->scale[1] }, tr[2] = { t->offset[0], t->offset[1] };
        set_floats(e, x, "inputs:scale", "float2", UT_VEC2F, sc);
        set_floats(e, x, "inputs:translation", "float2", UT_VEC2F, tr);
        attr(e, x, "outputs:result", "float2");
        st_src = sub_path(e, x, ".outputs:result");
    }
    connect(e, tp, "inputs:st", "float2", st_src);
    m->tex_prims[m->ntex] = tp;
    m->tex_keys[m->ntex++] = t;
    return tp;
}

static const char* tex_output(Exp* e, UsdPrim* tp, int channel) {
    static const char* const outs[5] = { "outputs:r", "outputs:g", "outputs:b", "outputs:a", "outputs:rgb" };
    int k = channel >= 0 && channel <= 3 ? channel : 4;
    if (!usd_prop(tp, outs[k])) attr(e, tp, outs[k], k == 4 ? "float3" : "float");
    char suffix[32];
    snprintf(suffix, sizeof suffix, ".%s", outs[k]);
    return sub_path(e, tp, suffix);
}

// An input of the preview surface: its value, or a connection to its texture.
static void surface_input(Exp* e, MatCtx* m, UsdPrim* sh, const char* name, const char* type, int ut, const float* v,
                          const IoTexture* t) {
    if (t && t->path[0]) {
        UsdPrim* tp = texture_prim(e, m, t, false);
        if (tp) {
            int ch = t->channel;
            if (ut == UT_VEC3F && ch >= 0 && ch < 3) ch = -1; // a color fed by one channel: the color output
            if (ut == UT_FLOAT && ch < 0) ch = 0;               // a scalar fed by the color: its red channel
            connect(e, sh, name, type, tex_output(e, tp, ch));
            return;
        }
    }
    UsdProp* pr = attr(e, sh, name, type);
    if (pr) pr->def = usd_v_float(e->a, ut, v);
}

static const char* mtlx_asset(void* user, const char* path) { return texture_asset(user, path); }

static void write_material(Exp* e, int mi) {
    if (mi < 0 || mi >= e->s->material_count || e->mat_path[mi]) return;
    const Material* mat = &e->s->materials[mi];
    IoPbr p;
    io_pbr_from_material(mat, &p);
    if (p.approximated) e->approx_materials++;
    if (!e->mats_scope) e->mats_scope = usd_new_prim(e->a, e->root, "_materials", "Scope", USD_SPEC_DEF);
    MatCtx m;
    memset(&m, 0, sizeof m);
    m.mat = usd_new_prim(e->a, e->mats_scope, child_name(e, e->mats_scope, mat->name), "Material", USD_SPEC_DEF);
    e->mat_path[mi] = path_of(e, m.mat);
    UsdPrim* sh = usd_new_prim(e->a, m.mat, "Principled_BSDF", "Shader", USD_SPEC_DEF);
    connect(e, m.mat, "outputs:surface", "token", sub_path(e, sh, ".outputs:surface"));
    set_string(e, m.mat, "userProperties:blender:data_name", mat->name, true);
    set_token(e, sh, "info:id", "UsdPreviewSurface", true);
    float v1;
    surface_input(e, &m, sh, "inputs:diffuseColor", "color3f", UT_VEC3F, p.base_color, &p.base_color_tex);
    float em[3] = { p.emission_color[0] * p.emission_strength, p.emission_color[1] * p.emission_strength,
                    p.emission_color[2] * p.emission_strength };
    if (p.emission_tex.path[0] || em[0] > 0 || em[1] > 0 || em[2] > 0)
        surface_input(e, &m, sh, "inputs:emissiveColor", "color3f", UT_VEC3F, em, &p.emission_tex);
    v1 = p.metallic;
    surface_input(e, &m, sh, "inputs:metallic", "float", UT_FLOAT, &v1, &p.metallic_tex);
    v1 = p.roughness;
    surface_input(e, &m, sh, "inputs:roughness", "float", UT_FLOAT, &v1, &p.roughness_tex);
    v1 = p.ior;
    surface_input(e, &m, sh, "inputs:ior", "float", UT_FLOAT, &v1, NULL);
    v1 = p.alpha;
    surface_input(e, &m, sh, "inputs:opacity", "float", UT_FLOAT, &v1, &p.alpha_tex);
    if (p.alpha_cutoff > 0) set_float(e, sh, "inputs:opacityThreshold", p.alpha_cutoff);
    v1 = p.coat;
    surface_input(e, &m, sh, "inputs:clearcoat", "float", UT_FLOAT, &v1, NULL);
    v1 = p.coat_roughness;
    surface_input(e, &m, sh, "inputs:clearcoatRoughness", "float", UT_FLOAT, &v1, NULL);
    if (p.normal_tex.path[0]) {
        UsdPrim* tp = texture_prim(e, &m, &p.normal_tex, true);
        if (tp) connect(e, sh, "inputs:normal", "normal3f", tex_output(e, tp, -1));
    }
    attr(e, sh, "outputs:surface", "token");
    if (e->opt->materialx) { // P6: the MaterialX network too (outputs:mtlx:surface)
        MtlxGraph g;
        bool approx = false;
        int model = e->opt->materialx_model >= 0 && e->opt->materialx_model < MTLX_MODEL_COUNT ? e->opt->materialx_model : 0;
        if (mtlx_graph_from_material(mat, (MtlxModel)model, &g, &approx)) usd_mtlx_write(e->a, m.mat, &g, mtlx_asset, e);
        mtlx_graph_free(&g);
    }
    e->rep->materials++;
}

// --- Geometry ------------------------------------------------------------------------------------------------------

static UsdValue v_floats(Exp* e, int type, const float* data, uint32_t n) { return usd_v_array(e->a, type, data, n); }

static void write_points(Exp* e, UsdProp* pr, const Mesh* m, double t, bool sample) {
    float* buf = ua_alloc_raw(e->a, sizeof(float) * 3 * (m->vert_count ? m->vert_count : 1));
    if (!buf) return;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        buf[v * 3] = m->co[v].x;
        buf[v * 3 + 1] = m->co[v].y;
        buf[v * 3 + 2] = m->co[v].z;
    }
    UsdValue val = usd_v_array_ref(UT_VEC3F, buf, m->vert_count);
    if (sample) usd_add_sample(e->a, pr, t, val);
    else pr->def = val;
}

static void write_extent(Exp* e, UsdPrim* p, const Mesh* m) {
    float ext[6] = { 0, 0, 0, 0, 0, 0 };
    for (uint32_t v = 0; v < m->vert_count; v++) {
        const vec3 c = m->co[v];
        if (v == 0) ext[0] = ext[3] = c.x, ext[1] = ext[4] = c.y, ext[2] = ext[5] = c.z;
        ext[0] = fminf(ext[0], c.x), ext[1] = fminf(ext[1], c.y), ext[2] = fminf(ext[2], c.z);
        ext[3] = fmaxf(ext[3], c.x), ext[4] = fmaxf(ext[4], c.y), ext[5] = fmaxf(ext[5], c.z);
    }
    UsdProp* pr = attr(e, p, "extent", "float3[]");
    if (pr) pr->def = v_floats(e, UT_VEC3F, ext, 2);
}

// Joint index of each vertex group of the mesh in the skeleton's joint order (-1: no deform bone of that name).
static int skin_mesh(Exp* e, UsdPrim* mp, const Object* o, const Mesh* m, const Object* arm_o, UsdPrim* skel) {
    const Armature* a = object_armature_c(e->s, arm_o);
    if (!a || m->vgroup_count == 0) return 0;
    int* joint_of = malloc(sizeof(int) * (size_t)m->vgroup_count);
    if (!joint_of) return 0;
    int used = 0;
    for (int g = 0; g < m->vgroup_count; g++) {
        int b = armature_find_bone(a, m->vgroups[g].name);
        joint_of[g] = b >= 0 && a->bones[b].deform ? b : -1;
        used += joint_of[g] >= 0;
    }
    if (!used) {
        free(joint_of);
        return 0;
    }
    int k = 1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        int c = 0;
        for (int g = 0; g < m->vgroup_count; g++) c += joint_of[g] >= 0 && m->vgroups[g].w[v] > 0.0f;
        if (c > k) k = c;
    }
    int* ix = ua_alloc(e->a, sizeof(int) * (size_t)k * (m->vert_count ? m->vert_count : 1));
    float* w = ua_alloc(e->a, sizeof(float) * (size_t)k * (m->vert_count ? m->vert_count : 1));
    if (!ix || !w) {
        free(joint_of);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        int c = 0;
        float sum = 0;
        for (int g = 0; g < m->vgroup_count && c < k; g++) {
            float x = m->vgroups[g].w[v];
            if (joint_of[g] < 0 || x <= 0.0f) continue;
            ix[v * (uint32_t)k + (uint32_t)c] = joint_of[g];
            w[v * (uint32_t)k + (uint32_t)c] = x;
            sum += x;
            c++;
        }
        if (sum > 0)
            for (int q = 0; q < c; q++) w[v * (uint32_t)k + (uint32_t)q] /= sum; // like the modifier's normalization
        else e->unweighted++;
    }
    usd_add_api(e->a, mp, "SkelBindingAPI");
    UsdProp* pi = attr(e, mp, "primvars:skel:jointIndices", "int[]");
    UsdProp* pw = attr(e, mp, "primvars:skel:jointWeights", "float[]");
    if (pi && pw) {
        pi->def = usd_v_array_ref(UT_INT, ix, (uint32_t)k * m->vert_count);
        pi->interpolation = "vertex";
        pi->element_size = k;
        pw->def = usd_v_array_ref(UT_FLOAT, w, (uint32_t)k * m->vert_count);
        pw->interpolation = "vertex";
        pw->element_size = k;
    }
    // The mesh in the skeleton's space at bind time (the armature object's space)
    mat4 ainv;
    mat4_inverse(object_matrix(arm_o), &ainv);
    mat4 g = mat4_mul(ainv, object_matrix(o));
    double gd[16];
    for (int i = 0; i < 16; i++) gd[i] = g.m[i];
    UsdProp* gb = attr(e, mp, "primvars:skel:geomBindTransform", "matrix4d");
    if (gb) gb->def = usd_v_double(e->a, UT_MATRIX4D, gd);
    rel(e, mp, "skel:skeleton", path_of(e, skel));
    free(joint_of);
    return 1;
}

// M6c: the mesh's named attributes as primvars: color attributes as color3f/color4f, the 2-component corner ones (other
// UV maps) as texCoord2f, the others as float / float3; points vertex, corners faceVarying (in face-vertex order), faces
// uniform.
static void write_attrs(Exp* e, UsdPrim* mp, const Mesh* m) {
    const MeshAttrs* as = m->attrs;
    for (int i = 0; as && i < as->count; i++) {
        const MeshAttr* a = &as->items[i];
        if (!a->data || a->count != mesh_attr_domain_count(m, a->domain) || a->name[0] == '.' || a->name[0] == '_') continue;
        const char* type = a->comps == 1 ? "float[]" : a->comps == 2 ? "texCoord2f[]" : a->comps == 3 ? (a->is_color ? "color3f[]" : "float3[]")
                         : "color4f[]";
        int ut = a->comps == 1 ? UT_FLOAT : a->comps == 2 ? UT_VEC2F : a->comps == 3 ? UT_VEC3F : UT_VEC4F;
        char name[MESH_ATTR_NAME_LEN + 16], id[MESH_ATTR_NAME_LEN];
        usd_identifier(a->name, id, sizeof id);
        if (strcmp(id, "st") == 0 || strcmp(id, "normals") == 0) continue; // the UV map and the normals have theirs
        snprintf(name, sizeof name, "primvars:%s", id);
        if (usd_prop(mp, name)) continue;
        uint32_t n = a->count;
        float* v = ua_alloc_raw(e->a, sizeof(float) * a->comps * (n ? n : 1));
        if (!v) continue;
        if (a->domain == MESH_ATTR_CORNER) { // face-vertex order
            uint32_t l = 0;
            for (uint32_t f = 0; f < m->face_count; f++)
                for (uint32_t k = 0; k < m->face_size[f]; k++, l++)
                    memcpy(v + (size_t)l * a->comps, a->data + (size_t)(m->face_start[f] + k) * a->comps, sizeof(float) * a->comps);
            n = l;
        } else memcpy(v, a->data, sizeof(float) * a->comps * n);
        UsdProp* pr = attr(e, mp, name, type);
        if (!pr) continue;
        pr->def = usd_v_array_ref(ut, v, n);
        pr->interpolation = a->domain == MESH_ATTR_POINT ? "vertex" : a->domain == MESH_ATTR_CORNER ? "faceVarying" : "uniform";
    }
}

static int blend_shape_keys(const Exp* e, int oi);

static void write_mesh(Exp* e, int oi, UsdPrim* mp) {
    const Object* o = &e->s->objects[oi];
    const Mesh* m = io_export_mesh(e->s, o, e->opt);
    if (!m) return;
    // M6c: objects sharing a mesh (Alt+D) as it is (no modifiers, skin, blend shapes or baked deformation): the first
    // writes it, the others reference its prim
    bool shareable = e->shared_mesh && o->mesh >= 0 && m == &e->s->meshes[o->mesh] && e->skin_arm[oi] < 0 &&
                     !e->opt->apply_deform && blend_shape_keys(e, oi) == 0;
    if (shareable && e->shared_mesh[o->mesh]) {
        UsdRef* r = ua_alloc(e->a, sizeof *r);
        bool* rp = ua_alloc(e->a, sizeof *rp);
        if (r && rp) {
            r->asset = "";
            r->prim = path_of(e, e->shared_mesh[o->mesh]);
            r->scale = 1.0;
            mp->refs = r;
            mp->ref_payload = rp;
            mp->nrefs = 1;
            e->instances++;
            if (e->opt->materials && o->slot_count == 1 && object_material(o, 0) >= 0) {
                write_material(e, object_material(o, 0));
                usd_add_api(e->a, mp, "MaterialBindingAPI");
                rel(e, mp, "material:binding", e->mat_path[object_material(o, 0)]);
            }
            return;
        }
    }
    if (shareable && o->slot_count <= 1) e->shared_mesh[o->mesh] = mp;
    UsdProp* pts = attr(e, mp, "points", "point3f[]");
    if (pts) write_points(e, pts, m, 0, false);
    write_extent(e, mp, m);
    int* counts = ua_alloc_raw(e->a, sizeof(int) * (m->face_count ? m->face_count : 1));
    int* loops = ua_alloc_raw(e->a, sizeof(int) * (m->loop_count ? m->loop_count : 1));
    if (!counts || !loops) return;
    uint32_t l = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        counts[f] = (int)m->face_size[f];
        for (uint32_t k = 0; k < m->face_size[f]; k++) loops[l++] = (int)m->loops[m->face_start[f] + k];
    }
    UsdProp* fc = attr(e, mp, "faceVertexCounts", "int[]");
    if (fc) fc->def = usd_v_array_ref(UT_INT, counts, m->face_count);
    UsdProp* fi = attr(e, mp, "faceVertexIndices", "int[]");
    if (fi) fi->def = usd_v_array_ref(UT_INT, loops, l);
    if (e->opt->normals) { // per corner: the face's normal (flat) or the corner normal Tlender shades with (smooth)
        float* n = ua_alloc_raw(e->a, sizeof(float) * 3 * (l ? l : 1));
        bool smooth = mesh_smooth_face_count(m) > 0;
        vec3* vn = smooth ? malloc(sizeof(vec3) * ((size_t)m->loop_count + 1)) : NULL;
        if (vn) mesh_corner_normals(m, vn);
        if (n && (!smooth || vn)) {
            l = 0;
            for (uint32_t f = 0; f < m->face_count; f++) {
                vec3 fnrm = mesh_face_normal(m, f);
                for (uint32_t k = 0; k < m->face_size[f]; k++, l++) {
                    vec3 c = vn && mesh_face_smooth(m, f) ? vn[m->face_start[f] + k] : fnrm;
                    n[l * 3] = c.x, n[l * 3 + 1] = c.y, n[l * 3 + 2] = c.z;
                }
            }
            UsdProp* np = attr(e, mp, "normals", "normal3f[]");
            if (np) {
                np->def = usd_v_array_ref(UT_VEC3F, n, l);
                np->interpolation = "faceVarying";
            }
        }
        free(vn);
    }
    if (e->opt->uvs && mesh_has_uv(m) && m->loop_count) { // faceVarying with indices: the corners of a vertex share equal UVs
        float* uv = ua_alloc_raw(e->a, sizeof(float) * 2 * m->loop_count);
        int* ui = ua_alloc_raw(e->a, sizeof(int) * m->loop_count);
        int32_t* head = malloc(sizeof(int32_t) * (m->vert_count ? m->vert_count : 1)); // per vertex: its last UV
        int32_t* next = malloc(sizeof(int32_t) * m->loop_count);                       // per UV: the vertex's previous
        if (uv && ui && head && next) {
            memset(head, 0xff, sizeof(int32_t) * (m->vert_count ? m->vert_count : 1));
            uint32_t nu = 0;
            l = 0;
            for (uint32_t f = 0; f < m->face_count; f++)
                for (uint32_t k = 0; k < m->face_size[f]; k++, l++) {
                    uint32_t corner = m->face_start[f] + k, v = m->loops[corner];
                    const float* c = m->uv[corner];
                    int32_t u = head[v];
                    while (u >= 0 && (uv[u * 2] != c[0] || uv[u * 2 + 1] != c[1])) u = next[u];
                    if (u < 0) {
                        u = (int32_t)nu++;
                        uv[u * 2] = c[0], uv[u * 2 + 1] = c[1];
                        next[u] = head[v];
                        head[v] = u;
                    }
                    ui[l] = u;
                }
            UsdProp* st = attr(e, mp, "primvars:st", "texCoord2f[]");
            UsdProp* si = attr(e, mp, "primvars:st:indices", "int[]");
            if (st && si) {
                st->def = usd_v_array_ref(UT_VEC2F, uv, nu);
                st->interpolation = "faceVarying";
                si->def = usd_v_array_ref(UT_INT, ui, l);
            }
        }
        free(head);
        free(next);
    }
    write_attrs(e, mp, m); // M6c
    set_token(e, mp, "subdivisionScheme", "none", true);
    set_bool(e, mp, "doubleSided", true, true);
    // Materials: one binding, or a GeomSubset per used slot
    if (e->opt->materials && o->slot_count > 0) {
        int used[TL_MAX_SLOTS] = { 0 }, nused = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            int k = m->face_mat ? m->face_mat[f] : 0;
            if (k >= o->slot_count) k = o->slot_count - 1;
            if (!used[k]++) nused++;
        }
        if (m->face_count == 0) used[0] = 1, nused = 1;
        for (int k = 0; k < o->slot_count; k++)
            if (used[k]) write_material(e, object_material(o, k));
        usd_add_api(e->a, mp, "MaterialBindingAPI");
        if (nused <= 1) {
            for (int k = 0; k < o->slot_count; k++)
                if (used[k] && object_material(o, k) >= 0) rel(e, mp, "material:binding", e->mat_path[object_material(o, k)]);
        } else {
            set_token(e, mp, "subsetFamily:materialBind:familyType", "nonOverlapping", true);
            for (int k = 0; k < o->slot_count; k++) {
                int mi = object_material(o, k);
                if (!used[k] || mi < 0) continue;
                int* idx = ua_alloc_raw(e->a, sizeof(int) * (size_t)used[k]);
                if (!idx) continue;
                int n = 0;
                for (uint32_t f = 0; f < m->face_count; f++) {
                    int s = m->face_mat ? m->face_mat[f] : 0;
                    if (s >= o->slot_count) s = o->slot_count - 1;
                    if (s == k) idx[n++] = (int)f;
                }
                UsdPrim* sub = usd_new_prim(e->a, mp, child_name(e, mp, e->s->materials[mi].name), "GeomSubset", USD_SPEC_DEF);
                usd_add_api(e->a, sub, "MaterialBindingAPI");
                set_token(e, sub, "elementType", "face", true);
                set_token(e, sub, "familyName", "materialBind", true);
                UsdProp* ip = attr(e, sub, "indices", "int[]");
                if (ip) ip->def = usd_v_array_ref(UT_INT, idx, (uint32_t)n);
                rel(e, sub, "material:binding", e->mat_path[mi]);
            }
        }
    }
    e->rep->meshes++;
    e->rep->vertices += (int)m->vert_count;
    e->rep->faces += (int)m->face_count;
}

// --- Cameras, lights -----------------------------------------------------------------------------------------------

static void write_camera(Exp* e, const Object* o, UsdPrim* p) {
    // Blender's: focal length and apertures in tenths of a scene unit (mm / 100), the apertures of the render frame (the
    // sensor fit counts), the shift as aperture offsets, the clipping range and the depth of field (camera.h)
    const RenderSettings* r = &e->s->render;
    const CameraSettings* cs = &o->cam;
    CameraView cv;
    camera_view_params(cs, o->cam_lens_mm, r->res_x > 0 ? r->res_x : 1920, r->res_y > 0 ? r->res_y : 1080, &cv);
    bool ortho = cs->type == CAM_ORTHO;
    float k = ortho ? 10.0f : o->cam_lens_mm / 100.0f; // tangents (or meters) -> tenths of a unit on the film
    set_float(e, p, "focalLength", o->cam_lens_mm / 100.0f);
    set_float(e, p, "horizontalAperture", 2.0f * cv.half_w * k);
    set_float(e, p, "verticalAperture", 2.0f * cv.half_h * k);
    if (cv.off_x != 0.0f) set_float(e, p, "horizontalApertureOffset", cv.off_x * k);
    if (cv.off_y != 0.0f) set_float(e, p, "verticalApertureOffset", cv.off_y * k);
    set_token(e, p, "projection", ortho ? "orthographic" : "perspective", false);
    float clip[2] = { cs->clip_start, cs->clip_end };
    set_floats(e, p, "clippingRange", "float2", UT_VEC2F, clip);
    if (cs->use_dof) {
        set_float(e, p, "fStop", cs->fstop);
        set_float(e, p, "focusDistance", scene_camera_focus(e->s, o));
    }
    e->rep->cameras++;
}

static const char* light_type_name(const Object* o) {
    switch (o->light_type) {
    case LIGHT_SUN: return "DistantLight";
    case LIGHT_AREA: return o->light_shape == AREA_DISK || o->light_shape == AREA_ELLIPSE ? "DiskLight" : "RectLight";
    default: return "SphereLight";
    }
}

static void write_light(Exp* e, const Object* o, UsdPrim* p) {
    float c[3] = { o->light_color[0], o->light_color[1], o->light_color[2] };
    set_floats(e, p, "inputs:color", "color3f", UT_VEC3F, c);
    set_bool(e, p, "inputs:normalize", true, false);
    switch (o->light_type) {
    case LIGHT_SUN:
        set_float(e, p, "inputs:intensity", o->light_power_w / 4.0f);
        set_float(e, p, "inputs:angle", o->light_angle * 0.5f * 180.0f / TL_PI);
        break;
    case LIGHT_AREA:
        set_float(e, p, "inputs:intensity", o->light_power_w / TL_PI);
        if (o->light_shape == AREA_DISK || o->light_shape == AREA_ELLIPSE) {
            set_float(e, p, "inputs:radius", (o->light_shape == AREA_ELLIPSE ? 0.25f * (o->light_size + o->light_size_y)
                                                                               : 0.5f * o->light_size));
            if (o->light_shape == AREA_ELLIPSE) e->ellipses++;
        } else {
            set_float(e, p, "inputs:width", o->light_size);
            set_float(e, p, "inputs:height", o->light_shape == AREA_SQUARE ? o->light_size : o->light_size_y);
        }
        break;
    default:
        set_float(e, p, "inputs:intensity", o->light_power_w / TL_PI);
        set_float(e, p, "inputs:radius", o->light_radius);
        if (o->light_type == LIGHT_SPOT) {
            usd_add_api(e->a, p, "ShapingAPI");
            set_float(e, p, "inputs:shaping:cone:angle", o->light_spot_size * 0.5f * 180.0f / TL_PI);
            set_float(e, p, "inputs:shaping:cone:softness", o->light_spot_blend);
        }
        break;
    }
    e->rep->lights++;
}

// --- Skeletons -----------------------------------------------------------------------------------------------------

static const char** joint_paths(Exp* e, const Armature* a, bool* renamed) {
    const char** j = ua_alloc(e->a, sizeof(char*) * (size_t)(a->bone_count + 1));
    char** names = calloc((size_t)a->bone_count + 1, sizeof(char*));
    *renamed = false;
    if (!j || !names) {
        free(names);
        return j;
    }
    for (int b = 0; b < a->bone_count; b++) { // parents come before their children in Tlender's bone lists? not always
        char id[TL_BONE_NAME_LEN + 8];
        usd_identifier(a->bones[b].name, id, sizeof id);
        // Unique among the siblings
        char buf[TL_BONE_NAME_LEN + 16];
        snprintf(buf, sizeof buf, "%s", id);
        for (int k = 1;; k++) {
            bool clash = false;
            for (int o = 0; o < b && !clash; o++)
                clash = a->bones[o].parent == a->bones[b].parent && names[o] && strcmp(names[o], buf) == 0;
            if (!clash) break;
            snprintf(buf, sizeof buf, "%s_%d", id, k);
        }
        names[b] = ua_strdup(e->a, buf);
        if (strcmp(buf, a->bones[b].name) != 0) *renamed = true;
    }
    for (int b = 0; b < a->bone_count; b++) {
        char buf[2048];
        size_t n = 0;
        int chain[256], k = 0;
        for (int q = b; q >= 0 && k < 256; q = a->bones[q].parent) chain[k++] = q;
        buf[0] = '\0';
        while (k-- > 0 && n < sizeof buf) n += (size_t)snprintf(buf + n, sizeof buf - n, "%s%s", n ? "/" : "", names[chain[k]]);
        j[b] = ua_strdup(e->a, buf);
    }
    free(names);
    return j;
}

static void mat_to_doubles(mat4 m, double* d) {
    for (int i = 0; i < 16; i++) d[i] = m.m[i];
}

// The local joint transforms of the current pose: (parent joint)^-1 * pose, in TRS. The parent joint is the one the
// TRS values rebuild (not the exact pose), so what a TRS cannot hold (the shear of a parent's non-uniform scale)
// does not add up down the chain.
static void bone_local_one(const Armature* a, int b, mat4* J, uint8_t* done, float* t, float* q, float* s, int depth) {
    if (done[b] || depth > 1000) return;
    int p = a->bones[b].parent;
    if (p >= 0) bone_local_one(a, p, J, done, t, q, s, depth + 1);
    mat4 base = p >= 0 ? J[p] : mat4_identity(), binv;
    mat4 l = a->bones[b].pose;
    if (p >= 0 && mat4_inverse(base, &binv)) l = mat4_mul(binv, l);
    vec3 loc, scl;
    mat4 rot;
    mat4_decompose(l, &loc, &rot, &scl);
    float qq[4];
    quat_from_mat4(rot, qq);
    t[b * 3] = loc.x, t[b * 3 + 1] = loc.y, t[b * 3 + 2] = loc.z;
    memcpy(q + b * 4, qq, sizeof qq);
    s[b * 3] = scl.x, s[b * 3 + 1] = scl.y, s[b * 3 + 2] = scl.z;
    J[b] = mat4_mul(base, mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(qq), mat4_scale(scl))));
    done[b] = 1;
}

static void bone_locals(const Armature* a, float* t, float* q, float* s) {
    mat4* J = malloc(sizeof(mat4) * (size_t)(a->bone_count + 1));
    uint8_t* done = calloc((size_t)a->bone_count + 1, 1);
    if (J && done)
        for (int b = 0; b < a->bone_count; b++) bone_local_one(a, b, J, done, t, q, s, 0);
    free(J);
    free(done);
}

static UsdPrim* write_skeleton(Exp* e, int oi, UsdPrim* sp) {
    const Object* o = &e->s->objects[oi];
    const Armature* a = object_armature_c(e->s, o);
    if (!a) return NULL;
    bool renamed;
    const char** joints = joint_paths(e, a, &renamed);
    UsdProp* jp = attr(e, sp, "joints", "token[]");
    if (jp) {
        jp->def = usd_v_array_ref(UT_TOKEN, (void*)joints, (uint32_t)a->bone_count);
        jp->uniform = true;
    }
    double* bind = ua_alloc_raw(e->a, sizeof(double) * 16 * (size_t)(a->bone_count + 1));
    double* rest = ua_alloc_raw(e->a, sizeof(double) * 16 * (size_t)(a->bone_count + 1));
    float* lens = ua_alloc_raw(e->a, sizeof(float) * (size_t)(a->bone_count + 1));
    if (!bind || !rest || !lens) return NULL;
    for (int b = 0; b < a->bone_count; b++) {
        mat_to_doubles(a->bones[b].rest, bind + b * 16);
        mat4 l = a->bones[b].rest;
        if (a->bones[b].parent >= 0) {
            mat4 pinv;
            mat4_inverse(a->bones[a->bones[b].parent].rest, &pinv);
            l = mat4_mul(pinv, l);
        }
        mat_to_doubles(l, rest + b * 16);
        lens[b] = a->bones[b].length;
    }
    UsdProp* bp = attr(e, sp, "bindTransforms", "matrix4d[]");
    if (bp) {
        bp->def = usd_v_array_ref(UT_MATRIX4D, bind, (uint32_t)a->bone_count);
        bp->uniform = true;
    }
    UsdProp* rp = attr(e, sp, "restTransforms", "matrix4d[]");
    if (rp) {
        rp->def = usd_v_array_ref(UT_MATRIX4D, rest, (uint32_t)a->bone_count);
        rp->uniform = true;
    }
    UsdProp* lp = attr(e, sp, "primvars:blender:bone_lengths", "float[]");
    if (lp) {
        lp->def = usd_v_array_ref(UT_FLOAT, lens, (uint32_t)a->bone_count);
        lp->interpolation = "uniform";
    }
    if (renamed) { // the original names (".L"/".R" are not valid joint names)
        const char** names = ua_alloc(e->a, sizeof(char*) * (size_t)(a->bone_count + 1));
        if (names) {
            for (int b = 0; b < a->bone_count; b++) names[b] = ua_strdup(e->a, a->bones[b].name);
            UsdProp* np = attr(e, sp, "userProperties:tlender:bone_names", "string[]");
            if (np) {
                np->def = usd_v_array_ref(UT_STRING, (void*)names, (uint32_t)a->bone_count);
                np->custom = true;
                np->uniform = true;
            }
        }
    }
    usd_add_api(e->a, sp, "SkelBindingAPI");
    e->rep->armatures++;
    e->rep->bones += a->bone_count;
    return sp;
}

// SkelAnimation of the skeleton: defaults from the current pose, samples filled by the frame loop.
static UsdPrim* write_skel_anim(Exp* e, int oi, UsdPrim* sp) {
    const Object* o = &e->s->objects[oi];
    const Armature* a = object_armature_c(e->s, o);
    const Action* act = scene_action_c(e->s, o->layer_action[0]);
    UsdPrim* ap = usd_new_prim(e->a, sp, child_name(e, sp, act ? act->name : "Animation"), "SkelAnimation", USD_SPEC_DEF);
    UsdProp* jp = attr(e, ap, "joints", "token[]");
    const UsdProp* sj = usd_prop(sp, "joints");
    if (jp && sj) {
        jp->def = sj->def;
        jp->uniform = true;
    }
    attr(e, ap, "translations", "float3[]");
    attr(e, ap, "rotations", "quatf[]");
    attr(e, ap, "scales", "half3[]");
    rel(e, sp, "skel:animationSource", path_of(e, ap));
    (void)a;
    return ap;
}

// --- Blend shapes --------------------------------------------------------------------------------------------------

// Shape keys written as blend shapes: every key after the Basis (none with Apply Deformation, which bakes them).
static int blend_shape_keys(const Exp* e, int oi) {
    const Object* o = &e->s->objects[oi];
    if (e->opt->apply_deform || o->type != OBJ_MESH || o->mesh < 0 || !e->data[oi]) return 0;
    const ShapeKeys* sk = e->s->meshes[o->mesh].sk;
    return sk && sk->count > 1 && sk->edit_key < 0 ? sk->count - 1 : 0;
}

static BsAnim* bs_entry(Exp* e, UsdPrim* anim) {
    for (int i = 0; i < e->nbs; i++)
        if (e->bs[i].anim == anim) return &e->bs[i];
    if (e->nbs >= e->bscap) {
        int cap = e->bscap ? e->bscap * 2 : 8;
        BsAnim* n = realloc(e->bs, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        e->bs = n;
        e->bscap = cap;
    }
    BsAnim* b = &e->bs[e->nbs++];
    memset(b, 0, sizeof *b);
    b->anim = anim;
    return b;
}

static bool bs_add(BsAnim* b, int obj, int key, const char* name) {
    if (b->n >= b->cap) {
        int cap = b->cap ? b->cap * 2 : 16;
        int* o = realloc(b->obj, sizeof(int) * (size_t)cap);
        if (o) b->obj = o;
        int* k = realloc(b->key, sizeof(int) * (size_t)cap);
        if (k) b->key = k;
        const char** n = realloc((void*)b->name, sizeof(char*) * (size_t)cap);
        if (n) b->name = n;
        if (!o || !k || !n) return false;
        b->cap = cap;
    }
    b->obj[b->n] = obj, b->key[b->n] = key, b->name[b->n] = name;
    b->n++;
    return true;
}

// The UsdSkel blend shapes of a mesh, as Blender's exporter writes them: a BlendShape prim per key under the mesh
// (offsets from the key's relative key, Absolute mode: from the Basis, at the points that move), skel:blendShapes and
// skel:blendShapeTargets on the mesh, and the weights as channels of a SkelAnimation: the armature's skeleton when the
// mesh is skinned, else a skeleton of one joint the mesh is bound to (the object's prim becomes a SkelRoot).
static void write_blend_shapes(Exp* e, int oi) {
    int nk = blend_shape_keys(e, oi);
    if (!nk) return;
    Scene* s = e->s;
    const Object* o = &s->objects[oi];
    const Mesh* m = &s->meshes[o->mesh];
    const ShapeKeys* sk = m->sk;
    UsdPrim* mp = e->data[oi];
    UsdPrim* anim = NULL;
    int arm = e->skin_arm[oi];
    if (arm >= 0 && e->data[arm]) {
        if (!e->skel_anim) e->skel_anim = calloc((size_t)s->object_count + 1, sizeof *e->skel_anim);
        if (!e->skel_anim) return;
        if (!e->skel_anim[arm]) e->skel_anim[arm] = write_skel_anim(e, arm, e->data[arm]);
        anim = e->skel_anim[arm];
    } else {
        UsdPrim* xp = e->xf[oi];
        bool in_root = false;
        for (UsdPrim* q = xp->parent; q; q = q->parent) in_root |= strcmp(q->type_name, "SkelRoot") == 0;
        if (!in_root) xp->type_name = "SkelRoot";
        UsdPrim* sp = usd_new_prim(e->a, xp, child_name(e, xp, "Skel"), "Skeleton", USD_SPEC_DEF);
        if (!sp) return;
        static const char* const joint[1] = { "joint1" };
        double id[16] = { 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1 };
        double* mats = ua_alloc_raw(e->a, sizeof id);
        if (!mats) return;
        memcpy(mats, id, sizeof id);
        UsdProp* jp = attr(e, sp, "joints", "token[]");
        if (jp) jp->def = usd_v_strs(e->a, UT_TOKEN, joint, 1), jp->uniform = true;
        UsdProp* bp = attr(e, sp, "bindTransforms", "matrix4d[]");
        if (bp) bp->def = usd_v_array_ref(UT_MATRIX4D, mats, 1), bp->uniform = true;
        UsdProp* rp = attr(e, sp, "restTransforms", "matrix4d[]");
        if (rp) rp->def = usd_v_array_ref(UT_MATRIX4D, mats, 1), rp->uniform = true;
        usd_add_api(e->a, sp, "SkelBindingAPI");
        anim = usd_new_prim(e->a, sp, "Anim", "SkelAnimation", USD_SPEC_DEF);
        if (!anim) return;
        rel(e, sp, "skel:animationSource", path_of(e, anim));
        uint32_t nv = m->vert_count ? m->vert_count : 1;
        int* ix = ua_alloc(e->a, sizeof(int) * nv); // zeros: every point on the joint, with weight 1
        float* w = ua_alloc_raw(e->a, sizeof(float) * nv);
        if (!ix || !w) return;
        for (uint32_t v = 0; v < nv; v++) w[v] = 1.0f;
        usd_add_api(e->a, mp, "SkelBindingAPI");
        UsdProp* pi = attr(e, mp, "primvars:skel:jointIndices", "int[]");
        UsdProp* pw = attr(e, mp, "primvars:skel:jointWeights", "float[]");
        if (pi && pw) {
            pi->def = usd_v_array_ref(UT_INT, ix, m->vert_count);
            pi->interpolation = "vertex";
            pi->element_size = 1;
            pw->def = usd_v_array_ref(UT_FLOAT, w, m->vert_count);
            pw->interpolation = "vertex";
            pw->element_size = 1;
        }
        rel(e, mp, "skel:skeleton", path_of(e, sp));
    }
    BsAnim* b = anim ? bs_entry(e, anim) : NULL;
    if (!b) return;
    uint32_t nv = m->vert_count;
    vec3* d = malloc(sizeof *d * (nv ? nv : 1));
    vec3* r = malloc(sizeof *r * (nv ? nv : 1));
    const char** tokens = ua_alloc(e->a, sizeof(char*) * (size_t)nk);
    UsdProp* tp = usd_add_prop(e->a, mp, "skel:blendShapeTargets");
    if (!d || !r || !tokens || !tp) goto out;
    tp->rel = true;
    for (int t = 0; t < nk; t++) {
        int k = t + 1, rk = sk->use_relative && sk->keys[k].relative >= 0 && sk->keys[k].relative < sk->count ? sk->keys[k].relative : 0;
        shapekey_offsets(m, k, d);
        shapekey_offsets(m, rk, r);
        uint32_t cnt = 0;
        for (uint32_t v = 0; v < nv; v++) {
            vec3 x = v3_sub(d[v], r[v]);
            cnt += fabsf(x.x) >= 1e-7f || fabsf(x.y) >= 1e-7f || fabsf(x.z) >= 1e-7f;
        }
        float* off = ua_alloc_raw(e->a, sizeof(float) * 3 * (cnt ? cnt : 1));
        int* pts = ua_alloc_raw(e->a, sizeof(int) * (cnt ? cnt : 1));
        if (!off || !pts) break;
        cnt = 0;
        for (uint32_t v = 0; v < nv; v++) {
            vec3 x = v3_sub(d[v], r[v]);
            if (fabsf(x.x) < 1e-7f && fabsf(x.y) < 1e-7f && fabsf(x.z) < 1e-7f) continue;
            off[cnt * 3] = x.x, off[cnt * 3 + 1] = x.y, off[cnt * 3 + 2] = x.z;
            pts[cnt++] = (int)v;
        }
        UsdPrim* bp = usd_new_prim(e->a, mp, child_name(e, mp, sk->keys[k].name), "BlendShape", USD_SPEC_DEF);
        if (!bp) break;
        UsdProp* op = attr(e, bp, "offsets", "vector3f[]");
        if (op) op->def = usd_v_array_ref(UT_VEC3F, off, cnt), op->uniform = true;
        UsdProp* ip = attr(e, bp, "pointIndices", "int[]");
        if (ip) ip->def = usd_v_array_ref(UT_INT, pts, cnt), ip->uniform = true;
        usd_add_target(e->a, tp, path_of(e, bp));
        // the channel's token: the key's name, unique among the animation's channels (meshes sharing a skeleton)
        char name[TL_SHAPEKEY_NAME_LEN + 16];
        snprintf(name, sizeof name, "%s", sk->keys[k].name);
        for (int n = 1;; n++) {
            bool used = false;
            for (int c = 0; c < b->n && !used; c++) used = strcmp(b->name[c], name) == 0;
            if (!used) break;
            snprintf(name, sizeof name, "%s_%d", sk->keys[k].name, n);
        }
        tokens[t] = ua_strdup(e->a, name);
        if (!bs_add(b, oi, k, tokens[t])) break;
        e->rep->shape_keys++;
    }
    UsdProp* np = attr(e, mp, "skel:blendShapes", "token[]");
    if (np) np->def = usd_v_strs(e->a, UT_TOKEN, tokens, (uint32_t)nk), np->uniform = true;
out:
    free(d);
    free(r);
}

// The weights of every blend shape channel at the current state (the keys' slot weights: their values, the Absolute
// interpolation), as defaults or time samples of blendShapeWeights.
static void blend_shapes_sample(Exp* e, double t, bool sample) {
    for (int i = 0; i < e->nbs; i++) {
        BsAnim* b = &e->bs[i];
        float* w = ua_alloc_raw(e->a, sizeof(float) * (size_t)(b->n ? b->n : 1));
        UsdProp* wp = usd_prop(b->anim, "blendShapeWeights");
        if (!wp) wp = attr(e, b->anim, "blendShapeWeights", "float[]");
        if (!w || !wp) continue;
        float wb[1025];
        for (int c = 0; c < b->n; c++) {
            const Mesh* m = &e->s->meshes[e->s->objects[b->obj[c]].mesh];
            float* sw = m->sk->count <= 1025 ? wb : malloc(sizeof(float) * (size_t)m->sk->count);
            if (!sw) {
                w[c] = 0.0f;
                continue;
            }
            shapekeys_slot_weights(m, sw);
            w[c] = sw[b->key[c]];
            if (sw != wb) free(sw);
        }
        UsdValue v = usd_v_array_ref(UT_FLOAT, w, (uint32_t)b->n);
        if (sample) usd_add_sample(e->a, wp, t, v);
        else wp->def = v;
    }
}

static void skel_anim_sample(Exp* e, int oi, UsdPrim* ap, double t, bool sample) {
    const Armature* a = object_armature_c(e->s, &e->s->objects[oi]);
    if (!a || !ap) return;
    int n = a->bone_count;
    float* tr = ua_alloc_raw(e->a, sizeof(float) * 3 * (size_t)(n + 1));
    float* q = ua_alloc_raw(e->a, sizeof(float) * 4 * (size_t)(n + 1));
    float* sc = ua_alloc_raw(e->a, sizeof(float) * 3 * (size_t)(n + 1));
    if (!tr || !q || !sc) return;
    bone_locals(a, tr, q, sc);
    UsdValue vt = usd_v_array_ref(UT_VEC3F, tr, (uint32_t)n), vq = usd_v_array_ref(UT_QUATF, q, (uint32_t)n),
             vs = usd_v_array_ref(UT_VEC3H, sc, (uint32_t)n);
    UsdProp* pt = usd_prop(ap, "translations");
    UsdProp* pq = usd_prop(ap, "rotations");
    UsdProp* ps = usd_prop(ap, "scales");
    if (sample) {
        // keep each quaternion on the side of the previous sample (no flips between frames)
        if (pq && pq->nsamples) {
            const float* prev = pq->samples[pq->nsamples - 1].p;
            for (int b = 0; b < n; b++) {
                float d = 0;
                for (int k = 0; k < 4; k++) d += prev[b * 4 + k] * q[b * 4 + k];
                if (d < 0)
                    for (int k = 0; k < 4; k++) q[b * 4 + k] = -q[b * 4 + k];
            }
        }
        usd_add_sample(e->a, pt, t, vt);
        usd_add_sample(e->a, pq, t, vq);
        usd_add_sample(e->a, ps, t, vs);
    } else {
        pt->def = vt;
        pq->def = vq;
        ps->def = vs;
    }
}

static bool values_equal(const UsdValue* a, const UsdValue* b) {
    if (a->type != b->type || a->n != b->n) return false;
    size_t bytes = (size_t)a->n * (size_t)usd_type_comps(a->type) * (size_t)usd_type_storage(a->type);
    return memcmp(a->p, b->p, bytes) == 0;
}

// Samples that never change become the default.
static void collapse(UsdProp* pr) {
    if (!pr || pr->nsamples == 0) return;
    for (int i = 1; i < pr->nsamples; i++)
        if (!values_equal(&pr->samples[0], &pr->samples[i])) return;
    pr->def = pr->samples[0];
    pr->nsamples = 0;
}

// --- Transforms ----------------------------------------------------------------------------------------------------

typedef struct XformOps {
    UsdProp *t, *r, *s, *m;
} XformOps;

static bool trs_exact(mat4 m, vec3* loc, vec3* euler, vec3* scale, vec3 prev) {
    mat4 rot;
    mat4_decompose(m, loc, &rot, scale);
    *euler = mat4_to_euler_compat(rot, prev);
    mat4 back = mat4_trs(*loc, *euler, *scale);
    float err = 0, mag = 1e-6f;
    for (int i = 0; i < 16; i++) err = fmaxf(err, fabsf(back.m[i] - m.m[i])), mag = fmaxf(mag, fabsf(m.m[i]));
    return err <= 1e-5f * mag;
}

static void xform_value(Exp* e, XformOps* x, mat4 m, double t, bool sample, vec3* prev) {
    vec3 loc, eul, scl;
    if (x->m) {
        double d[16];
        mat_to_doubles(m, d);
        UsdValue v = usd_v_double(e->a, UT_MATRIX4D, d);
        if (sample) usd_add_sample(e->a, x->m, t, v);
        else x->m->def = v;
        return;
    }
    trs_exact(m, &loc, &eul, &scl, *prev);
    *prev = eul;
    double tv[3] = { loc.x, loc.y, loc.z };
    float rv[3] = { eul.x * 180.0f / TL_PI, eul.y * 180.0f / TL_PI, eul.z * 180.0f / TL_PI };
    float sv[3] = { scl.x, scl.y, scl.z };
    UsdValue vt = usd_v_double(e->a, UT_VEC3D, tv), vr = usd_v_float(e->a, UT_VEC3F, rv), vs = usd_v_float(e->a, UT_VEC3F, sv);
    if (sample) {
        usd_add_sample(e->a, x->t, t, vt);
        usd_add_sample(e->a, x->r, t, vr);
        usd_add_sample(e->a, x->s, t, vs);
    } else {
        x->t->def = vt;
        x->r->def = vr;
        x->s->def = vs;
    }
}

static void xform_ops(Exp* e, UsdPrim* p, const mat4* frames, int n, bool sample) {
    // A matrix op when some frame's matrix has a shear that loc/rot/scale cannot hold
    bool exact = true;
    vec3 prev = v3(0, 0, 0);
    for (int i = 0; i < n && exact; i++) {
        vec3 l, r, s;
        exact = trs_exact(frames[i], &l, &r, &s, prev);
        prev = r;
    }
    XformOps x = { 0 };
    const char* order[3];
    int no;
    if (exact) {
        x.t = attr(e, p, "xformOp:translate", "double3");
        x.r = attr(e, p, "xformOp:rotateXYZ", "float3");
        x.s = attr(e, p, "xformOp:scale", "float3");
        order[0] = "xformOp:translate", order[1] = "xformOp:rotateXYZ", order[2] = "xformOp:scale";
        no = 3;
    } else {
        x.m = attr(e, p, "xformOp:transform", "matrix4d");
        order[0] = "xformOp:transform";
        no = 1;
        e->sheared++;
    }
    UsdProp* op = attr(e, p, "xformOpOrder", "token[]");
    if (op) {
        op->def = usd_v_strs(e->a, UT_TOKEN, order, (uint32_t)no);
        op->uniform = true;
    }
    prev = v3(0, 0, 0);
    for (int i = 0; i < n; i++) xform_value(e, &x, frames[i], e->f0 + (double)i * e->step, sample, &prev);
    collapse(x.t);
    collapse(x.r);
    collapse(x.s);
    collapse(x.m);
}

// --- Scene ---------------------------------------------------------------------------------------------------------

static mat4 usd_world(Exp* e, int oi) {
    return mat4_mul(e->conv, object_matrix(&e->s->objects[oi]));
}

// The local matrix of an object's prim: its world relative to the prim it sits under.
static mat4 prim_local(Exp* e, int oi) {
    mat4 w = usd_world(e, oi);
    int p = e->usd_parent[oi];
    if (p < 0) return w;
    mat4 pinv;
    if (!mat4_inverse(usd_world(e, p), &pinv)) return w;
    return mat4_mul(pinv, w);
}

static void sample_frame(Exp* e, int fi) {
    for (int i = 0; i < e->s->object_count; i++)
        if (e->mask[i]) e->local[(size_t)i * (size_t)e->nframes + (size_t)fi] = prim_local(e, i);
}

// Saved state of what evaluating other frames changes (restored after the frame loop).
typedef struct Saved {
    vec3* loc;
    vec3* rot;
    vec3* scale;
    Bone** bones;
    float* props;
    float** sk;   // per mesh: its shape key values and evaluation time
} Saved;

static void save_state(Scene* s, Saved* sv) {
    memset(sv, 0, sizeof *sv);
    int n = s->object_count;
    sv->loc = malloc(sizeof(vec3) * (size_t)(n + 1));
    sv->rot = malloc(sizeof(vec3) * (size_t)(n + 1));
    sv->scale = malloc(sizeof(vec3) * (size_t)(n + 1));
    sv->bones = calloc((size_t)s->armature_cap + 1, sizeof(Bone*));
    sv->props = malloc(sizeof(float) * (size_t)(s->rig.prop_count + 1));
    if (!sv->loc || !sv->rot || !sv->scale || !sv->bones || !sv->props) return;
    for (int i = 0; i < n; i++) sv->loc[i] = s->objects[i].loc, sv->rot[i] = s->objects[i].rot, sv->scale[i] = s->objects[i].scale;
    for (int a = 0; a < s->armature_cap; a++) {
        if (!s->armatures[a].used || !s->armatures[a].bone_count) continue;
        sv->bones[a] = malloc(sizeof(Bone) * (size_t)s->armatures[a].bone_count);
        if (sv->bones[a]) memcpy(sv->bones[a], s->armatures[a].bones, sizeof(Bone) * (size_t)s->armatures[a].bone_count);
    }
    sv->sk = calloc((size_t)s->mesh_cap + 1, sizeof *sv->sk);
    for (int mi = 0; sv->sk && mi < s->mesh_cap; mi++) {
        const ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
        if (!sk || !(sv->sk[mi] = malloc(sizeof(float) * ((size_t)sk->count + 1)))) continue;
        for (int k = 0; k < sk->count; k++) sv->sk[mi][k] = sk->keys[k].value;
        sv->sk[mi][sk->count] = sk->eval_time;
    }
    for (int p = 0; p < s->rig.prop_count; p++) sv->props[p] = s->rig.props[p].value;
}

static void restore_state(Scene* s, Saved* sv) {
    if (sv->loc && sv->rot && sv->scale)
        for (int i = 0; i < s->object_count; i++)
            s->objects[i].loc = sv->loc[i], s->objects[i].rot = sv->rot[i], s->objects[i].scale = sv->scale[i];
    for (int a = 0; sv->bones && a < s->armature_cap; a++) {
        if (!sv->bones[a]) continue;
        for (int b = 0; b < s->armatures[a].bone_count; b++) {
            Bone* bn = &s->armatures[a].bones[b];
            bn->loc = sv->bones[a][b].loc;
            memcpy(bn->quat, sv->bones[a][b].quat, sizeof bn->quat);
            bn->scale = sv->bones[a][b].scale;
            bn->bbone_pose = sv->bones[a][b].bbone_pose;
            memcpy(bn->cons, sv->bones[a][b].cons, sizeof bn->cons);
        }
        free(sv->bones[a]);
    }
    if (sv->props)
        for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = sv->props[p];
    free(sv->loc);
    free(sv->rot);
    free(sv->scale);
    free(sv->bones);
    for (int mi = 0; sv->sk && mi < s->mesh_cap; mi++) {
        ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
        if (sk && sv->sk[mi]) {
            for (int k = 0; k < sk->count; k++) sk->keys[k].value = sv->sk[mi][k];
            sk->eval_time = sv->sk[mi][sk->count];
        }
        free(sv->sk[mi]);
    }
    free(sv->sk);
    free(sv->props);
    rig_invalidate(s);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static bool has_exported_child(const Exp* e, int oi) {
    for (int i = 0; i < e->s->object_count; i++)
        if (e->mask[i] && e->usd_parent[i] == oi) return true;
    return false;
}

static bool under(const Exp* e, int oi, int ancestor) {
    for (int p = e->usd_parent[oi], k = 0; p >= 0 && k < 100000; p = e->usd_parent[p], k++)
        if (p == ancestor) return true;
    return false;
}

static bool build(Exp* e) {
    Scene* s = e->s;
    int n = s->object_count;
    e->mask = io_export_object_mask(s, e->opt);
    e->usd_parent = malloc(sizeof(int) * (size_t)(n + 1));
    e->xf = calloc((size_t)n + 1, sizeof(UsdPrim*));
    e->data = calloc((size_t)n + 1, sizeof(UsdPrim*));
    e->skin_arm = malloc(sizeof(int) * (size_t)(n + 1));
    e->mat_path = calloc((size_t)s->material_count + 1, sizeof(char*));
    e->shared_mesh = calloc((size_t)s->mesh_cap + 1, sizeof(UsdPrim*));
    if (!e->mask || !e->usd_parent || !e->xf || !e->data || !e->skin_arm || !e->mat_path || !e->shared_mesh) return false;
    for (int i = 0; i < n; i++) {
        int p = s->objects[i].parent; // the nearest exported ancestor (bone parents: their armature)
        while (p >= 0 && p < n && !e->mask[p]) p = s->objects[p].parent;
        e->usd_parent[i] = p >= 0 && p < n ? p : -1;
        const Object* o = &s->objects[i];
        e->skin_arm[i] = -1;
        if (e->mask[i] && o->type == OBJ_MESH && o->deform_modifier && !e->opt->apply_deform && e->opt->armatures &&
            o->deform_armature >= 0 && o->deform_armature < n && e->mask[o->deform_armature])
            e->skin_arm[i] = o->deform_armature;
    }
    // UsdSkel skins only under a SkelRoot: armatures are SkelRoots when their skinned meshes are inside them, else the
    // root prim is the SkelRoot
    bool root_skel = false;
    for (int i = 0; i < n; i++)
        if (e->skin_arm[i] >= 0 && !under(e, i, e->skin_arm[i])) root_skel = true;
    const char* root_name = e->hooks && e->hooks->root_name ? e->hooks->root_name : "root";
    e->root = usd_new_prim(e->a, e->L->root, root_name, root_skel ? "SkelRoot" : "Xform", USD_SPEC_DEF);
    if (!e->root) return false;
    { // Blender's marker of its export root: its importer makes no object for it
        UsdValue inner = { UT_DICT, false, 1, ua_alloc(e->a, sizeof(UsdDict)) };
        UsdValue outer = { UT_DICT, false, 1, ua_alloc(e->a, sizeof(UsdDict)) };
        UsdDict* di = inner.p;
        UsdDict* d = outer.p;
        if (di && d) {
            di->n = 1;
            di->keys = ua_alloc(e->a, sizeof(char*));
            di->vals = ua_alloc(e->a, sizeof(UsdValue));
            d->n = 1;
            d->keys = ua_alloc(e->a, sizeof(char*));
            d->vals = ua_alloc(e->a, sizeof(UsdValue));
            if (di->keys && di->vals && d->keys && d->vals) {
                di->keys[0] = "generated";
                di->vals[0] = usd_v_bool(e->a, true);
                d->keys[0] = "Blender";
                d->vals[0] = inner;
                usd_add_meta(e->a, e->root, "customData", outer);
            }
        }
    }
    e->L->default_prim = "root";
    // Prims, parents first
    int* order = malloc(sizeof(int) * (size_t)(n + 1));
    uint8_t* done = calloc((size_t)n + 1, 1);
    if (!order || !done) {
        free(order);
        free(done);
        return false;
    }
    int no = 0;
    for (int pass = 0; pass < n + 1 && no < n; pass++)
        for (int i = 0; i < n; i++)
            if (!done[i] && (e->usd_parent[i] < 0 || done[e->usd_parent[i]])) {
                done[i] = 1;
                order[no++] = i;
            }
    for (int k = 0; k < no; k++) {
        int i = order[k];
        if (!e->mask[i]) continue;
        const Object* o = &s->objects[i];
        UsdPrim* parent = e->usd_parent[i] >= 0 ? e->xf[e->usd_parent[i]] : e->root;
        if (!parent) parent = e->root;
        const char* type = o->type == OBJ_ARMATURE && !root_skel ? "SkelRoot" : "Xform";
        UsdPrim* xp = usd_new_prim(e->a, parent, child_name(e, parent, o->name), type, USD_SPEC_DEF);
        if (!xp) continue;
        e->xf[i] = xp;
        set_string(e, xp, "userProperties:blender:object_name", o->name, true);
        e->rep->objects++;
        UsdPrim* dp = NULL;
        switch (o->type) {
        case OBJ_CURVE: // its evaluated mesh, as Blender's exporter writes it
            if (o->mesh < 0) break;
            // fall through
        case OBJ_MESH:
            dp = usd_new_prim(e->a, xp, xp->name, "Mesh", USD_SPEC_DEF);
            write_mesh(e, i, dp);
            break;
        case OBJ_CAMERA:
            dp = usd_new_prim(e->a, xp, xp->name, "Camera", USD_SPEC_DEF);
            write_camera(e, o, dp);
            break;
        case OBJ_LIGHT:
            dp = usd_new_prim(e->a, xp, xp->name, light_type_name(o), USD_SPEC_DEF);
            write_light(e, o, dp);
            break;
        case OBJ_ARMATURE:
            dp = usd_new_prim(e->a, xp, xp->name, "Skeleton", USD_SPEC_DEF);
            write_skeleton(e, i, dp);
            break;
        default: break;
        }
        e->data[i] = dp;
        // Hidden: the data prim invisible (USD visibility is inherited: the visible children stay visible), or a
        // childless empty
        if (!o->visible && (dp || !has_exported_child(e, i))) set_token(e, dp ? dp : xp, "visibility", "invisible", false);
    }
    // Skin bindings once every skeleton prim exists
    for (int i = 0; i < n; i++)
        if (e->skin_arm[i] >= 0 && e->data[i] && e->data[e->skin_arm[i]]) {
            const Object* o = &s->objects[i];
            const Mesh* m = o->mesh >= 0 ? &s->meshes[o->mesh] : NULL;
            if (!m || !skin_mesh(e, e->data[i], o, m, &s->objects[e->skin_arm[i]], e->data[e->skin_arm[i]]))
                e->skin_arm[i] = -1;
        }
    // Blend shapes (they may add skeletons and animations), then the channel names of each animation
    for (int i = 0; i < n; i++) write_blend_shapes(e, i);
    for (int i = 0; i < e->nbs; i++) {
        UsdProp* np = attr(e, e->bs[i].anim, "blendShapes", "token[]");
        if (np) np->def = usd_v_strs(e->a, UT_TOKEN, e->bs[i].name, (uint32_t)e->bs[i].n), np->uniform = true;
    }
    free(order);
    free(done);
    return true;
}

// Transforms (and poses, deformed points) at every exported frame, or at the current state without animation.
// --- S41: caches of the simulations -----------------------------------------------------------------------------------

// The topology of a deformed mesh at a frame (a liquid's surface changes it; constant samples collapse to the default).
static void write_topology(Exp* e, UsdPrim* mp, const Mesh* m, double t) {
    int* counts = ua_alloc_raw(e->a, sizeof(int) * (m->face_count ? m->face_count : 1));
    int* loops = ua_alloc_raw(e->a, sizeof(int) * (m->loop_count ? m->loop_count : 1));
    UsdProp* fc = usd_prop(mp, "faceVertexCounts");
    UsdProp* fi = usd_prop(mp, "faceVertexIndices");
    if (!counts || !loops || !fc || !fi) return;
    uint32_t l = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        counts[f] = (int)m->face_size[f];
        for (uint32_t k = 0; k < m->face_size[f]; k++) loops[l++] = (int)m->loops[m->face_start[f] + k];
    }
    usd_add_sample(e->a, fc, t, usd_v_array_ref(UT_INT, counts, m->face_count));
    usd_add_sample(e->a, fi, t, usd_v_array_ref(UT_INT, loops, l));
}

// The particle systems' points: a Points prim per emitter under the root (the render's spheres: centers in the file's
// axes, widths = diameters).
static void make_particle_prims(Exp* e) {
    Scene* s = e->s;
    if (!e->part_prim) return;
    for (int i = 0; i < s->object_count; i++) {
        int sys[8];
        if (!e->mask[i] || particles_systems_of(s, i, sys, 8) <= 0) continue;
        char name[TL_NAME_LEN + 16];
        snprintf(name, sizeof name, "%s_particulas", s->objects[i].name);
        e->part_prim[i] = usd_new_prim(e->a, e->root, child_name(e, e->root, name), "Points", USD_SPEC_DEF);
        if (e->part_prim[i]) {
            attr(e, e->part_prim[i], "points", "point3f[]");
            UsdProp* w = attr(e, e->part_prim[i], "widths", "float[]");
            if (w) w->interpolation = "vertex";
            e->rep->objects++;
        }
    }
}

static void particles_sample(Exp* e, double t, bool sample) {
    Scene* s = e->s;
    if (!e->part_prim) return;
    bool any = false;
    for (int i = 0; i < s->object_count && !any; i++) any = e->part_prim[i] != NULL;
    if (!any) return;
    ParticleSpheres sp;
    memset(&sp, 0, sizeof sp);
    particles_render_spheres(s, true, &sp);
    for (int i = 0; i < s->object_count; i++) {
        UsdPrim* p = e->part_prim[i];
        if (!p) continue;
        int n = 0;
        for (int k = 0; k < sp.count; k++) n += sp.object[k] == i;
        float* pts = ua_alloc_raw(e->a, sizeof(float) * 3 * (size_t)(n ? n : 1));
        float* w = ua_alloc_raw(e->a, sizeof(float) * (size_t)(n ? n : 1));
        if (!pts || !w) continue;
        int j = 0;
        for (int k = 0; k < sp.count; k++) {
            if (sp.object[k] != i) continue;
            vec3 c = mat4_mul_point(e->conv, v3(sp.data[4 * k], sp.data[4 * k + 1], sp.data[4 * k + 2]));
            pts[3 * j] = c.x, pts[3 * j + 1] = c.y, pts[3 * j + 2] = c.z;
            vec3 r = mat4_mul_dir(e->conv, v3(sp.data[4 * k + 3], 0, 0));
            w[j++] = 2.0f * v3_len(r);
        }
        UsdProp* pp = usd_prop(p, "points");
        UsdProp* wp = usd_prop(p, "widths");
        UsdValue pv = usd_v_array_ref(UT_VEC3F, pts, (uint32_t)n), wv = usd_v_array_ref(UT_FLOAT, w, (uint32_t)n);
        if (sample) {
            if (pp) usd_add_sample(e->a, pp, t, pv);
            if (wp) usd_add_sample(e->a, wp, t, wv);
        } else {
            if (pp) pp->def = pv;
            if (wp) wp->def = wv;
        }
    }
    particles_spheres_free(&sp);
}

static bool sample(Exp* e) {
    Scene* s = e->s;
    int n = s->object_count;
    io_export_frames(s, e->opt, &e->f0, &e->f1, &e->step);
    e->anim = e->opt->animation;
    e->nframes = e->anim ? (e->f1 - e->f0) / e->step + 1 : 1;
    if (!e->anim) e->f0 = s->frame_current, e->step = 1;
    e->local = malloc(sizeof(mat4) * (size_t)(n ? n : 1) * (size_t)e->nframes);
    if (!e->local) return false;
    UsdPrim** anims = calloc((size_t)n + 1, sizeof(UsdPrim*));
    if (!anims) return false;
    e->part_prim = calloc((size_t)n + 1, sizeof(UsdPrim*));
    make_particle_prims(e); // S41
    for (int i = 0; i < n; i++) {
        if (!e->mask[i] || s->objects[i].type != OBJ_ARMATURE || !e->data[i]) continue;
        const Armature* a = object_armature_c(s, &s->objects[i]);
        bool posed = false;
        for (int b = 0; a && b < a->bone_count && !posed; b++) {
            mat4 d = a->bones[b].pose;
            for (int k = 0; k < 16; k++) posed |= fabsf(d.m[k] - a->bones[b].rest.m[k]) > 1e-6f;
        }
        if (e->skel_anim && e->skel_anim[i]) anims[i] = e->skel_anim[i];
        else if (e->anim || posed) anims[i] = write_skel_anim(e, i, e->data[i]);
    }
    if (!e->anim) {
        scene_update_world(s);
        scene_evaluate(s, -1);
        sample_frame(e, 0);
        for (int i = 0; i < n; i++)
            if (anims[i]) skel_anim_sample(e, i, anims[i], 0, false);
        blend_shapes_sample(e, 0, false);
        particles_sample(e, 0, false);
    } else {
        Saved sv;
        save_state(s, &sv);
        int cur = s->frame_current;
        for (int fi = 0; fi < e->nframes; fi++) {
            int f = e->f0 + fi * e->step;
            s->frame_current = f; // S41: simulations, caches and particles read the scene's frame (as when playing)
            anim_evaluate_scene(s, (float)f);
            scene_evaluate(s, -1);
            sample_frame(e, fi);
            blend_shapes_sample(e, f, true);
            for (int i = 0; i < n; i++) {
                if (anims[i]) skel_anim_sample(e, i, anims[i], f, true);
                if (e->opt->apply_deform && e->mask[i] && s->objects[i].type == OBJ_MESH && e->data[i]) {
                    const Mesh* m = object_eval_mesh(s, &s->objects[i]);
                    UsdProp* pp = usd_prop(e->data[i], "points");
                    if (m && pp) write_points(e, pp, m, f, true);
                    if (m) write_topology(e, e->data[i], m, f); // S41
                }
            }
            particles_sample(e, f, true); // S41
        }
        s->frame_current = cur;
        restore_state(s, &sv);
        for (int i = 0; i < e->nbs; i++) collapse(usd_prop(e->bs[i].anim, "blendShapeWeights"));
        for (int i = 0; i < n; i++) {
            if (anims[i]) {
                collapse(usd_prop(anims[i], "translations"));
                collapse(usd_prop(anims[i], "rotations"));
                collapse(usd_prop(anims[i], "scales"));
            }
            if (e->data[i]) {
                collapse(usd_prop(e->data[i], "points"));
                collapse(usd_prop(e->data[i], "faceVertexCounts"));
                collapse(usd_prop(e->data[i], "faceVertexIndices"));
            }
            if (e->part_prim && e->part_prim[i]) {
                collapse(usd_prop(e->part_prim[i], "points"));
                collapse(usd_prop(e->part_prim[i], "widths"));
            }
        }
        e->rep->frames = e->nframes;
    }
    for (int i = 0; i < n; i++)
        if (e->mask[i] && e->xf[i]) xform_ops(e, e->xf[i], e->local + (size_t)i * (size_t)e->nframes, e->nframes, e->anim);
    free(anims);
    return true;
}

static bool write_file(Exp* e) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", e->path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) {
        snprintf(e->err, sizeof e->err, TR("Não foi possível criar %s"), e->path);
        return false;
    }
    bool ok = true;
    if (e->kind == 1) {
        char* buf = malloc(1 << 20);
        if (buf) setvbuf(f, buf, _IOFBF, 1 << 20);
        ok = usda_write(e->L, f);
        if (fclose(f) != 0) ok = false;
        free(buf);
    } else {
        uint8_t* data = NULL;
        size_t len = 0;
        ok = usdc_write(e->L, &data, &len);
        if (ok && e->kind == 0) ok = fwrite(data, 1, len, f) == len;
        if (ok && e->kind == 2) { // the layer first, then the images
            const char* base = e->path;
            for (const char* c = e->path; *c; c++)
                if (*c == '/' || *c == '\\') base = c + 1;
            char lname[256];
            snprintf(lname, sizeof lname, "%s", base);
            char* dot = strrchr(lname, '.');
            if (dot) *dot = '\0';
            size_t ln = strlen(lname);
            snprintf(lname + ln, sizeof lname - ln, ".usdc");
            UsdZipFile* files = calloc((size_t)e->ntex + 1, sizeof *files);
            uint8_t** blobs = calloc((size_t)e->ntex + 1, sizeof *blobs);
            int nf = 0;
            if (files && blobs) {
                files[nf++] = (UsdZipFile){ lname, data, len };
                for (int i = 0; i < e->ntex; i++) {
                    FILE* in = tl_fopen(e->tex[i].src, "rb");
                    if (!in) continue;
                    fseek(in, 0, SEEK_END);
                    long sz = ftell(in);
                    fseek(in, 0, SEEK_SET);
                    blobs[i] = sz > 0 ? malloc((size_t)sz) : NULL;
                    if (blobs[i] && fread(blobs[i], 1, (size_t)sz, in) == (size_t)sz)
                        files[nf++] = (UsdZipFile){ e->tex[i].zip_name, blobs[i], (size_t)sz };
                    fclose(in);
                }
                ok = usd_zip_write(f, files, nf);
            } else ok = false;
            for (int i = 0; blobs && i < e->ntex; i++) free(blobs[i]);
            free(blobs);
            free(files);
        }
        free(data);
        if (fclose(f) != 0) ok = false;
    }
    if (!ok || !tl_replace_file(tmp, e->path)) {
        tl_remove_file(tmp);
        snprintf(e->err, sizeof e->err, TR("Erro ao gravar %s"), e->path);
        return false;
    }
    return true;
}

static const char* ext_of(const char* path) {
    const char* dot = strrchr(path, '.');
    const char* slash = strrchr(path, '/');
    const char* bs = strrchr(path, '\\');
    if (!dot || (slash && slash > dot) || (bs && bs > dot)) return "";
    return dot + 1;
}

bool usd_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    if (opt && opt->usd_edit_layer) return usd_layers_save(s, path, opt, rep, err, err_cap); // P6: only the edits
    return usd_export_ex(s, path, opt, rep, err, err_cap, NULL);
}

bool usd_export_ex(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap,
                   const UsdExportHooks* hooks) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    IoExportOptions defaults;
    if (!opt) {
        io_format_defaults(&g_io_usd, NULL, &defaults);
        opt = &defaults;
    }
    Exp* e = calloc(1, sizeof *e);
    if (!e) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    e->s = s;
    e->opt = opt;
    e->rep = rep;
    e->hooks = hooks;
    usd_stage_init(&e->st);
    e->a = &e->st.arena;
    // The kind: the variant; a .usda/.usdc/.usdz path that says another kind gets the variant's extension
    static const char* const EXT[3] = { "usdc", "usda", "usdz" };
    e->kind = opt->variant >= 0 && opt->variant <= 2 ? opt->variant : 0;
    const char* x = ext_of(path);
    snprintf(e->path, sizeof e->path, "%s", path);
    bool usd_ext = strcmp(x, "usdc") == 0 || strcmp(x, "usda") == 0 || strcmp(x, "usdz") == 0;
    if ((usd_ext && strcmp(x, EXT[e->kind]) != 0) || (!usd_ext && e->kind == 2) || !x[0]) {
        size_t stem = strlen(path) - (x[0] ? strlen(x) + 1 : 0);
        snprintf(e->path, sizeof e->path, "%.*s.%s", (int)stem, path, EXT[e->kind]);
        if (strcmp(e->path, path) != 0) io_report_warn(rep, TR("Gravado como %s (a variante escolhida)"), e->path);
    }
    e->L = usd_new_layer(&e->st, e->path);
    bool ok = e->L != NULL;
    if (ok) {
        // Z up like Blender (metersPerUnit 1); another up axis turns the scene to it
        e->conv = mat4_mul(io_axis_from_tlender(opt->forward, opt->up), mat4_scale(v3(opt->scale, opt->scale, opt->scale)));
        if (opt->scale <= 0) e->conv = io_axis_from_tlender(opt->forward, opt->up);
        if (hooks && hooks->conv) e->conv = *hooks->conv;
        e->L->up_axis = opt->up == IO_AXIS_Y || opt->up == IO_AXIS_NEG_Y ? "Y" : "Z";
        e->L->mpu = 1.0;
        e->L->has_mpu = true;
        e->L->doc = "Tlender";
        e->L->start = s->frame_start;
        e->L->end = s->frame_end;
        if (opt->animation) {
            int a, b, st;
            io_export_frames(s, opt, &a, &b, &st);
            e->L->start = a;
            e->L->end = b;
        }
        e->L->has_start = e->L->has_end = true;
        e->L->tcps = e->L->fps = s->fps > 0 ? s->fps : 24.0;
        e->L->has_tcps = e->L->has_fps = true;
        scene_update_world(s); // world matrices and deformations of the current state (no animation re-run)
        scene_evaluate(s, -1);
        ok = build(e) && sample(e);
        if (!ok) snprintf(e->err, sizeof e->err, "%s", TR("Memória insuficiente."));
    }
    if (ok) ok = write_file(e);
    if (ok) usd_cache_close(e->path); // S41: a Mesh Sequence Cache reading this file reads it again
    if (ok && hooks && hooks->on_object)
        for (int i = 0; i < s->object_count; i++)
            if (e->mask[i] && e->xf[i]) hooks->on_object(hooks->user, i, path_of(e, e->xf[i]), e->data[i] ? path_of(e, e->data[i]) : NULL);
    if (ok) {
        if (e->unweighted) io_report_warn(rep, TR("%d vértices sem pesos (no USD eles vão para a origem)"), e->unweighted);
        if (e->approx_materials) io_report_warn(rep, TR("%d materiais aproximados pelo UsdPreviewSurface"), e->approx_materials);
        if (e->missing_images) io_report_warn(rep, TR("%d imagens não encontradas"), e->missing_images);
        if (e->ellipses) io_report_warn(rep, TR("%d luzes de área elípticas gravadas como disco"), e->ellipses);
        if (e->sheared) io_report_warn(rep, TR("%d transformações com cisalhamento gravadas como matriz"), e->sheared);
        if (e->instances) io_report_warn(rep, TR("%d objetos que dividem a malha gravados como referência a ela"), e->instances);
    } else if (err && err_cap) snprintf(err, err_cap, "%s", e->err[0] ? e->err : TR("Memória insuficiente."));
    rep->seconds = tl_time_seconds() - t0;
    free(e->mask);
    free(e->usd_parent);
    free(e->xf);
    free(e->data);
    free(e->skin_arm);
    free(e->mat_path);
    free(e->shared_mesh);
    free(e->part_prim);
    free(e->local);
    for (int i = 0; i < e->nbs; i++) {
        free(e->bs[i].obj);
        free(e->bs[i].key);
        free((void*)e->bs[i].name);
    }
    free(e->bs);
    free(e->skel_anim);
    free(e->tex);
    usd_stage_free(&e->st);
    free(e);
    return ok;
}

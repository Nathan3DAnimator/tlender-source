// glTF export (io_gltf.h), following Blender's exporter (io_scene_gltf2/blender/exp) with its defaults: +Y up, the
// armatures in their rest position with the joints' Y axis along the bone (the axis basis change of tree.py), the
// camera/light correction, skinned meshes in world space with up to 4 normalized weights per vertex (and a
// "neutral_bone" for vertices without any), materials as metallic-roughness + KHR extensions, lights in physical
// units (683 lm/W) and every animation sampled on each frame (LINEAR), one glTF animation per action. Variants: .glb
// (default), .gltf + .bin + textures, .gltf with data URIs. The scene is left as it was.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "image.h"
#include "io_gltf_internal.h"
#include "nodes.h"
#include "platform.h"
#include "rig.h"
#include "shapekey.h"
#include "shgroup.h"

enum { FMT_GLB = 0, FMT_SEPARATE, FMT_EMBEDDED };

typedef struct Blob {
    uint8_t* data;
    size_t len, cap;
    bool fail;
} Blob;

typedef struct View {
    size_t offset, length;
    int target;
} View;

typedef struct Accessor {
    int view, ctype, count, comps;
    const char* type;
    bool normalized, minmax;
    float min[16], max[16];
} Accessor;

typedef struct StrList {
    char** items;
    int count, cap;
} StrList;

typedef struct ENode {
    int object;           // Tlender object (-1: a joint or the neutral bone)
    int arm_object, bone; // joints: the armature object and the bone (-1: the neutral bone)
    int parent;           // ENode (-1: a root)
    char name[TL_NAME_LEN];
    mat4 world;           // Tlender world of what the node's TRS describe (joints: rest; cameras/lights: corrected)
    mat4 child_frame;     // the frame its object children are relative to (joints: the posed bone)
    mat4 bind;            // joints: the rest pose (world, corrected), for the inverse bind matrices
    bool skinned;         // a skinned mesh: no TRS (glTF ignores them)
    int mesh, camera, light, skin;
    // animation samples (glTF axes): per frame t[3] r[4] s[3]
    float* samples;
    float t[3], r[4], s[3]; // the TRS written in the file
    int morphs;           // morph targets of its mesh (the object's shape keys after the Basis)
    float* wsamples;      // their weights per frame (the keys' values)
} ENode;

typedef struct MeshKey {
    int mesh;             // Tlender mesh
    int mats[TL_MAX_SLOTS];
    bool skinned;
    int index;            // glTF mesh
} MeshKey;

typedef struct ImageEntry {
    char path[TL_IMAGE_PATH_LEN];
    int index;            // glTF image (-1: unusable)
} ImageEntry;

typedef struct Exp {
    Scene* s;
    const IoExportOptions* opt;
    IoReport* rep;
    int format;
    char path[1024], dir[1024], stem[256];
    Blob bin;
    View* views;
    int nviews, capviews;
    Accessor* accs;
    int naccs, capaccs;
    StrList nodes, meshes, materials, textures, samplers, images, skins, animations, cameras, lights;
    ENode* en;
    int nen, capen;
    int* node_of;         // object -> ENode (-1)
    int* eff_parent;      // object -> its nearest exported ancestor (-1)
    int* kid_start;       // object -> its first entry in kids (kid_start[i + 1]: the end)
    int* kids;
    int** joint_of;       // armature object -> bone -> ENode
    int* neutral_of;      // armature object -> its neutral bone ENode (-1)
    int* skin_of;         // armature object -> glTF skin (-1)
    bool* exported;
    int* mat_of;          // Tlender material -> glTF material (-2: not yet, -1: none)
    MeshKey* mkeys;
    int nmkeys, capmkeys;
    ImageEntry* imgs;
    int nimgs, capimgs;
    int (*tex_key)[2]; // image, sampler of each texture
    int ntex, captex;
    char sampler_keys[64][16];
    int nsamplers;
    bool ext_lights, ext_transform, ext_emissive, ext_ior, ext_transmission, ext_clearcoat, ext_sheen, ext_specular;
    int area_lights, approx_materials, bad_images, clip_textures, no_bake_layers;
    int frames;
    int* xjoint;          // the joints added at the tails of the VRM springs (ENodes, in their armature's skin)
    int nxj, capxj;
    char* vrm;            // the VRMC_springBone object (NULL: no spring)
    int vrm_jiggle;       // jiggle bones written as chains
} Exp;

// --- Buffers ------------------------------------------------------------------------------------

static void blob_put(Blob* b, const void* p, size_t n) {
    if (b->fail) return;
    if (b->len + n > b->cap) {
        size_t nc = b->cap ? b->cap : 65536;
        while (nc < b->len + n) nc *= 2;
        uint8_t* d = realloc(b->data, nc);
        if (!d) {
            b->fail = true;
            return;
        }
        b->data = d;
        b->cap = nc;
    }
    if (p) memcpy(b->data + b->len, p, n);
    else memset(b->data + b->len, 0, n);
    b->len += n;
}

static void blob_align(Blob* b, size_t a) {
    static const uint8_t zeros[16] = { 0 };
    size_t pad = (a - b->len % a) % a;
    if (pad) blob_put(b, zeros, pad);
}

static bool grow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int nc = *cap ? *cap * 2 : 16;
    while (nc < need) nc *= 2;
    void* q = realloc(*p, (size_t)nc * elem);
    if (!q) return false;
    *p = q;
    *cap = nc;
    return true;
}

static bool str_push(StrList* l, JsonWriter* w) {
    if (w->fail || !grow((void**)&l->items, &l->cap, l->count + 1, sizeof(char*))) {
        jw_free(w);
        return false;
    }
    l->items[l->count++] = w->buf;
    w->buf = NULL;
    jw_free(w);
    return true;
}

static void str_free(StrList* l) {
    for (int i = 0; i < l->count; i++) free(l->items[i]);
    free(l->items);
    memset(l, 0, sizeof *l);
}

static int add_view(Exp* e, const void* data, size_t len, int target) {
    blob_align(&e->bin, 4);
    if (!grow((void**)&e->views, &e->capviews, e->nviews + 1, sizeof(View))) return -1;
    View* v = &e->views[e->nviews];
    v->offset = e->bin.len;
    v->length = len;
    v->target = target;
    blob_put(&e->bin, data, len);
    return e->nviews++;
}

static int add_accessor(Exp* e, const void* data, int count, int comps, int ctype, int target, bool minmax) {
    size_t cs = ctype == GLTF_FLOAT || ctype == GLTF_UNSIGNED_INT ? 4 : ctype == GLTF_UNSIGNED_SHORT || ctype == GLTF_SHORT ? 2 : 1;
    int view = add_view(e, data, cs * (size_t)comps * (size_t)count, target);
    if (view < 0 || !grow((void**)&e->accs, &e->capaccs, e->naccs + 1, sizeof(Accessor))) return -1;
    Accessor* a = &e->accs[e->naccs];
    memset(a, 0, sizeof *a);
    a->view = view;
    a->ctype = ctype;
    a->count = count;
    a->comps = comps;
    a->type = comps == 1 ? "SCALAR" : comps == 2 ? "VEC2" : comps == 3 ? "VEC3" : comps == 4 ? "VEC4" : "MAT4";
    a->minmax = minmax && count > 0;
    if (a->minmax) {
        for (int k = 0; k < comps; k++) {
            a->min[k] = 1e30f;
            a->max[k] = -1e30f;
        }
        for (int i = 0; i < count; i++)
            for (int k = 0; k < comps; k++) {
                float v;
                if (ctype == GLTF_FLOAT) v = ((const float*)data)[(size_t)i * (size_t)comps + (size_t)k];
                else if (ctype == GLTF_UNSIGNED_INT) v = (float)((const uint32_t*)data)[(size_t)i * (size_t)comps + (size_t)k];
                else if (ctype == GLTF_UNSIGNED_SHORT) v = (float)((const uint16_t*)data)[(size_t)i * (size_t)comps + (size_t)k];
                else v = (float)((const uint8_t*)data)[(size_t)i * (size_t)comps + (size_t)k];
                if (v < a->min[k]) a->min[k] = v;
                if (v > a->max[k]) a->max[k] = v;
            }
    }
    return e->naccs++;
}

// --- Nodes ------------------------------------------------------------------------------------

static int new_enode(Exp* e) {
    if (!grow((void**)&e->en, &e->capen, e->nen + 1, sizeof(ENode))) return -1;
    ENode* n = &e->en[e->nen];
    memset(n, 0, sizeof *n);
    n->object = n->arm_object = n->bone = n->parent = -1;
    n->mesh = n->camera = n->light = n->skin = -1;
    n->world = n->child_frame = n->bind = mat4_identity();
    return e->nen++;
}

static mat4 axis_correction(void) { return mat4_from_quat(GLTF_QXM90); } // Blender's axis_basis_change (-90 about X)

// The exported parent of an object (ENode), following parents that are left out.
static int parent_enode(const Exp* e, const Object* o) {
    if (o->parent < 0 || o->parent >= e->s->object_count || !e->exported[o->parent]) return -1;
    if (o->parent_type == PARENT_BONE && e->joint_of[o->parent]) {
        const Armature* a = object_armature_c(e->s, &e->s->objects[o->parent]);
        int b = a ? armature_find_bone(a, o->parent_bone) : -1;
        if (b >= 0) return e->joint_of[o->parent][b];
    }
    return e->node_of[o->parent];
}

static bool add_object_nodes(Exp* e, int oi);
static bool object_animated(const Scene* s, const Object* o);

static bool add_joints(Exp* e, int oi) {
    Object* o = &e->s->objects[oi];
    Armature* a = object_armature(e->s, o);
    if (!a || !a->bone_count) return true;
    armature_update(a);
    e->joint_of[oi] = malloc(sizeof(int) * (size_t)a->bone_count);
    if (!e->joint_of[oi]) return false;
    for (int b = 0; b < a->bone_count; b++) e->joint_of[oi][b] = -1;
    mat4 aw = object_matrix(o), B = axis_correction();
    // The joints: the rest pose when an action moves the armature (Blender's "Use Rest Position Armature"), else the
    // current pose (the inverse bind matrices keep the rest pose: importers rebuild it from them)
    bool rest = object_animated(e->s, o);
    // Parents first (bone indices may come in any order)
    int done = 0, guard = 0;
    while (done < a->bone_count && guard++ <= a->bone_count) {
        for (int b = 0; b < a->bone_count; b++) {
            if (e->joint_of[oi][b] >= 0) continue;
            int p = a->bones[b].parent;
            if (p >= 0 && e->joint_of[oi][p] < 0) continue;
            int n = new_enode(e);
            if (n < 0) return false;
            ENode* en = &e->en[n];
            en->arm_object = oi;
            en->bone = b;
            en->parent = p >= 0 ? e->joint_of[oi][p] : e->node_of[oi];
            snprintf(en->name, sizeof en->name, "%s", a->bones[b].name);
            en->world = mat4_mul(mat4_mul(aw, rest ? a->bones[b].rest : a->bones[b].pose), B);
            en->bind = mat4_mul(mat4_mul(aw, a->bones[b].rest), B);
            // Its object children are relative to the joint (the posed bone head, axes corrected), as in Blender: the
            // importer moves them back to the tail
            en->child_frame = mat4_mul(mat4_mul(aw, a->bones[b].pose), B);
            e->joint_of[oi][b] = n;
            done++;
        }
    }
    e->rep->bones += a->bone_count;
    return true;
}

static bool add_object_nodes(Exp* e, int oi) {
    Object* o = &e->s->objects[oi];
    int n = new_enode(e);
    if (n < 0) return false;
    ENode* en = &e->en[n];
    en->object = oi;
    en->parent = parent_enode(e, o);
    snprintf(en->name, sizeof en->name, "%s", o->name);
    en->world = object_matrix(o);
    if (o->type == OBJ_CAMERA || o->type == OBJ_LIGHT) en->world = mat4_mul(en->world, axis_correction());
    en->child_frame = object_matrix(o);
    e->node_of[oi] = n;
    if (o->type == OBJ_ARMATURE && !add_joints(e, oi)) return false;
    // Children (parents first): objects whose nearest exported ancestor is this object
    for (int k = e->kid_start[oi]; k < e->kid_start[oi + 1]; k++)
        if (!add_object_nodes(e, e->kids[k])) return false;
    return true;
}

// The objects under each exported object (skipping the ones left out), as lists.
static bool object_children(Exp* e) {
    int no = e->s->object_count;
    e->kid_start = calloc((size_t)no + 2, sizeof(int));
    e->kids = malloc(sizeof(int) * ((size_t)no + 1));
    int* eff = malloc(sizeof(int) * ((size_t)no + 1));
    if (!e->kid_start || !e->kids || !eff) {
        free(eff);
        return false;
    }
    for (int i = 0; i < no; i++) {
        int p = e->s->objects[i].parent, guard = 0;
        while (p >= 0 && p < no && !e->exported[p] && guard++ < no) p = e->s->objects[p].parent;
        eff[i] = e->exported[i] && p >= 0 && p < no && e->exported[p] ? p : -1;
        if (eff[i] >= 0) e->kid_start[eff[i] + 1]++;
    }
    for (int i = 0; i < no; i++) e->kid_start[i + 1] += e->kid_start[i];
    int* fill = malloc(sizeof(int) * ((size_t)no + 1));
    if (!fill) {
        free(eff);
        return false;
    }
    memcpy(fill, e->kid_start, sizeof(int) * (size_t)no);
    for (int i = 0; i < no; i++)
        if (eff[i] >= 0) e->kids[fill[eff[i]]++] = i;
    e->eff_parent = eff;
    free(fill);
    return true;
}

// The local TRS of a node in glTF axes, from Tlender worlds.
static void local_trs(mat4 parent, mat4 world, float t[3], float r[4], float s[3]) {
    mat4 inv;
    if (!mat4_inverse(parent, &inv)) inv = mat4_identity();
    mat4 l = gltf_matrix_out(mat4_mul(inv, world));
    vec3 tt, ss;
    float q[4];
    gltf_decompose(l, &tt, q, &ss);
    t[0] = tt.x, t[1] = tt.y, t[2] = tt.z;
    r[0] = q[1], r[1] = q[2], r[2] = q[3], r[3] = q[0]; // x y z w
    s[0] = ss.x, s[1] = ss.y, s[2] = ss.z;
}

static mat4 parent_matrix(const Exp* e, const ENode* n) {
    if (n->parent < 0) return mat4_identity();
    const ENode* p = &e->en[n->parent];
    // Joints under joints (or under the armature) use the parent's world; objects under a bone, its posed frame
    if (p->bone >= 0 && n->object >= 0) return p->child_frame;
    return p->world;
}

// --- Materials ------------------------------------------------------------------------------------

static int sock_in(int type, const char* name) {
    const NodeDef* d = node_def(type);
    if (d)
        for (int i = 0; i < d->nin; i++)
            if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static const char* mime_of(const char* path, const uint8_t* p, size_t n) {
    (void)path;
    if (n >= 8 && memcmp(p, "\x89PNG", 4) == 0) return "image/png";
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8) return "image/jpeg";
    return NULL;
}

static uint8_t* read_file(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    *len = d ? (size_t)n : 0;
    return d;
}

static const char* base_name(const char* p) {
    const char* b = p;
    for (const char* c = p; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

// An image from bytes (owned by the caller), named like the file.
static int add_image_bytes(Exp* e, const char* name, const uint8_t* data, size_t len, const char* mime, const char* src_path) {
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    char stem[200];
    snprintf(stem, sizeof stem, "%s", name);
    char* dot = strrchr(stem, '.');
    if (dot) *dot = '\0';
    jw_kstr(&w, "name", stem);
    jw_kstr(&w, "mimeType", mime);
    int mode = e->opt->path_mode;
    if (e->format == FMT_GLB || e->format == FMT_EMBEDDED || mode == IO_PATH_EMBED) {
        if (e->format == FMT_GLB) {
            int v = add_view(e, data, len, 0);
            jw_kint(&w, "bufferView", v);
        } else {
            char* b64 = gltf_base64_encode(data, len);
            if (!b64) {
                jw_free(&w);
                return -1;
            }
            size_t n = strlen(b64) + strlen(mime) + 32;
            char* uri = malloc(n);
            if (uri) snprintf(uri, n, "data:%s;base64,%s", mime, b64);
            jw_kstr(&w, "uri", uri ? uri : "");
            free(uri);
            free(b64);
        }
    } else {
        // Separate files: next to the .gltf (Blender's default), or the path as the mode says
        char rel[TL_IMAGE_PATH_LEN] = "";
        bool ok = true;
        if (src_path && (mode == IO_PATH_ABSOLUTE || mode == IO_PATH_RELATIVE)) {
            ok = io_image_path_for_export(src_path, e->path, mode, rel, sizeof rel);
        } else if (src_path && mode == IO_PATH_AUTO) {
            ok = io_image_path_for_export(src_path, e->path, IO_PATH_AUTO, rel, sizeof rel);
            bool inside = rel[0] && !(rel[1] == ':' || rel[0] == '/' || rel[0] == '\\');
            if (!inside) ok = io_image_path_for_export(src_path, e->path, IO_PATH_COPY, rel, sizeof rel);
        } else if (src_path) {
            ok = io_image_path_for_export(src_path, e->path, IO_PATH_COPY, rel, sizeof rel);
        } else { // made here (combined metallic-roughness): written next to the file
            char dst[2048];
            snprintf(rel, sizeof rel, "%s", name);
            snprintf(dst, sizeof dst, "%s/%s", e->dir, name);
            ok = gltf_write_file(dst, data, len, NULL, 0);
        }
        if (!ok) e->bad_images++;
        char uri[TL_IMAGE_PATH_LEN * 3];
        size_t k = 0;
        bool abs = rel[0] && rel[1] == ':';
        if (abs) k += (size_t)snprintf(uri, sizeof uri, "file:///");
        for (const char* c = rel; *c && k + 4 < sizeof uri; c++) { // URI: forward slashes, spaces and % escaped
            if (*c == '\\') uri[k++] = '/';
            else if (*c == ' ' || *c == '%' || *c == '#') k += (size_t)snprintf(uri + k, sizeof uri - k, "%%%02X", (unsigned char)*c);
            else uri[k++] = *c;
        }
        uri[k] = '\0';
        jw_kstr(&w, "uri", uri);
    }
    jw_obj_end(&w);
    int index = e->images.count;
    return str_push(&e->images, &w) ? index : -1;
}

static int image_index(Exp* e, const char* path) {
    for (int i = 0; i < e->nimgs; i++)
        if (strcmp(e->imgs[i].path, path) == 0) return e->imgs[i].index;
    if (!grow((void**)&e->imgs, &e->capimgs, e->nimgs + 1, sizeof(ImageEntry))) return -1;
    ImageEntry* ie = &e->imgs[e->nimgs++];
    snprintf(ie->path, sizeof ie->path, "%s", path);
    ie->index = -1;
    size_t len;
    uint8_t* data = read_file(path, &len);
    const char* mime = data ? mime_of(path, data, len) : NULL;
    if (!mime) {
        e->bad_images++;
        free(data);
        return -1;
    }
    int idx = add_image_bytes(e, base_name(path), data, len, mime, path);
    free(data);
    e->imgs[e->nimgs - 1].index = idx;
    if (idx >= 0) e->rep->images++;
    return idx;
}

static int sampler_index(Exp* e, const IoTexture* t) {
    char key[16];
    snprintf(key, sizeof key, "%d%d", t->closest ? 1 : 0, t->extension);
    for (int i = 0; i < e->nsamplers; i++)
        if (strcmp(e->sampler_keys[i], key) == 0) return i;
    if (e->nsamplers >= 64) return 0;
    snprintf(e->sampler_keys[e->nsamplers], sizeof e->sampler_keys[0], "%s", key);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kint(&w, "magFilter", t->closest ? GLTF_NEAREST : GLTF_LINEAR);
    jw_kint(&w, "minFilter", t->closest ? 9984 : 9987); // NEAREST_MIPMAP_NEAREST / LINEAR_MIPMAP_LINEAR
    int wrap = t->extension == IMAGE_EXT_EXTEND || t->extension == IMAGE_EXT_CLIP ? GLTF_CLAMP_TO_EDGE
             : t->extension == IMAGE_EXT_MIRROR ? GLTF_MIRRORED_REPEAT : GLTF_REPEAT;
    if (t->extension == IMAGE_EXT_CLIP) e->clip_textures++;
    jw_kint(&w, "wrapS", wrap);
    jw_kint(&w, "wrapT", wrap);
    jw_obj_end(&w);
    str_push(&e->samplers, &w);
    return e->nsamplers++;
}

// A texture info {"index": ...} for an IoTexture (or an image made here, image >= 0); false when unusable.
static bool write_texture_info(Exp* e, JsonWriter* w, const char* key, const IoTexture* t, int image, float scale, bool has_scale) {
    if (image < 0) image = image_index(e, t->path);
    if (image < 0) return false;
    int smp = sampler_index(e, t);
    int tex = -1;
    for (int i = 0; i < e->ntex; i++) // one texture per image and sampler
        if (e->tex_key[i][0] == image && e->tex_key[i][1] == smp) tex = i;
    if (tex < 0) {
        JsonWriter tw;
        jw_init(&tw);
        jw_obj_begin(&tw);
        jw_kint(&tw, "sampler", smp);
        jw_kint(&tw, "source", image);
        jw_obj_end(&tw);
        tex = e->textures.count;
        if (!grow((void**)&e->tex_key, &e->captex, e->ntex + 1, sizeof *e->tex_key) || !str_push(&e->textures, &tw)) return false;
        e->tex_key[e->ntex][0] = image;
        e->tex_key[e->ntex++][1] = smp;
    }
    jw_key(w, key);
    jw_obj_begin(w);
    jw_kint(w, "index", tex);
    if (has_scale && scale != 1.0f) jw_kfloat(w, "scale", scale);
    bool identity = t->offset[0] == 0.0f && t->offset[1] == 0.0f && t->scale[0] == 1.0f && t->scale[1] == 1.0f && t->rotation == 0.0f;
    if (!identity) { // Blender's texture_transform_blender_to_gltf
        e->ext_transform = true;
        jw_key(w, "extensions");
        jw_obj_begin(w);
        jw_key(w, "KHR_texture_transform");
        jw_obj_begin(w);
        float off[2] = { t->offset[0] - t->scale[1] * sinf(t->rotation), 1.0f - t->offset[1] - t->scale[1] * cosf(t->rotation) };
        jw_kfloats(w, "offset", off, 2);
        if (t->rotation != 0.0f) jw_kfloat(w, "rotation", t->rotation);
        jw_kfloats(w, "scale", t->scale, 2);
        jw_obj_end(w);
        jw_obj_end(w);
    }
    jw_obj_end(w);
    return true;
}

// The constant factor of a Multiply between a texture and an input (Blender's importer builds these): a Math
// MULTIPLY or a Mix MULTIPLY whose other operand is a constant. Returns the node feeding the multiply's linked side
// through *src (link index), or -1 when the input is not such a multiply.
static int multiply_factor(const NodeTree* t, int to, int in, float factor[3], int* src_link) {
    int l = nodetree_input_link(t, to, in);
    if (l < 0) return -1;
    const Node* n = &t->nodes[t->links[l].from];
    int ni = t->links[l].from;
    if (n->type == NODE_MATH && n->prop[0] == MATH_MULTIPLY) {
        int l0 = nodetree_input_link(t, ni, 0), l1 = nodetree_input_link(t, ni, 1);
        if ((l0 >= 0) == (l1 >= 0)) return -1;
        factor[0] = factor[1] = factor[2] = n->in[l0 >= 0 ? 1 : 0][0];
        *src_link = l0 >= 0 ? l0 : l1;
        return ni;
    }
    if (n->type == NODE_MIX && n->prop[0] == MIX_DATA_COLOR && n->prop[1] == BLEND_MUL) {
        int fa = sock_in(NODE_MIX, "Factor"), a = sock_in(NODE_MIX, "A_Color"), b = sock_in(NODE_MIX, "B_Color");
        if (nodetree_input_link(t, ni, fa) >= 0 || n->in[fa][0] != 1.0f) return -1;
        int la = nodetree_input_link(t, ni, a), lb = nodetree_input_link(t, ni, b);
        if ((la >= 0) == (lb >= 0)) return -1;
        const float* c = n->in[la >= 0 ? b : a];
        factor[0] = c[0], factor[1] = c[1], factor[2] = c[2];
        *src_link = la >= 0 ? la : lb;
        return ni;
    }
    return -1;
}

// What io_pbr_from_material can't see: factors under Multiply nodes and the alpha clip (1 - (alpha < cutoff)).
// Rebuilds a temporary tree without them, reads it, and returns the factors.
typedef struct PbrExtra {
    float base[3], alpha, metal, rough, emission[3], transmission;
    bool clip;
    float cutoff;
} PbrExtra;

static void bypass(NodeTree* t, int to, int in, int src_link) {
    NodeLink lk = t->links[src_link];
    nodetree_unlink_input(t, to, in);
    nodetree_link(t, lk.from, lk.from_sock, to, in);
}

static void material_pbr(const Material* m, IoPbr* p, PbrExtra* x) {
    x->base[0] = x->base[1] = x->base[2] = 1.0f;
    x->emission[0] = x->emission[1] = x->emission[2] = 1.0f;
    x->alpha = x->metal = x->rough = x->transmission = 1.0f;
    x->clip = false;
    x->cutoff = 0.5f;
    NodeTree* t = m->tree ? malloc(sizeof *t) : NULL;
    if (!t) {
        io_pbr_from_material(m, p);
        return;
    }
    NodeTree* flat = NULL; // the node groups expanded
    memcpy(t, shgroup_view(m->tree, &flat), sizeof *t);
    free(flat);
    int bsdf = nodetree_surface_principled(t);
    if (bsdf >= 0) {
        int src;
        float f[3];
        int in_a = sock_in(NODE_BSDF_PRINCIPLED, "Alpha");
        // Alpha clip: SUBTRACT(1, LESS_THAN(x, cutoff))
        int la = nodetree_input_link(t, bsdf, in_a);
        if (la >= 0) {
            int sub = t->links[la].from;
            const Node* sn = &t->nodes[sub];
            int l1 = nodetree_input_link(t, sub, 1);
            if (sn->type == NODE_MATH && sn->prop[0] == MATH_SUBTRACT && nodetree_input_link(t, sub, 0) < 0 && sn->in[0][0] == 1.0f && l1 >= 0) {
                int lt = t->links[l1].from;
                const Node* ln = &t->nodes[lt];
                int l0 = nodetree_input_link(t, lt, 0);
                if (ln->type == NODE_MATH && ln->prop[0] == MATH_LESS_THAN && l0 >= 0 && nodetree_input_link(t, lt, 1) < 0) {
                    x->clip = true;
                    x->cutoff = ln->in[1][0];
                    bypass(t, bsdf, in_a, l0);
                }
            }
        }
        struct { const char* in; float* out; int n; } ins[] = {
            { "Base Color", x->base, 3 },    { "Alpha", &x->alpha, 1 },      { "Metallic", &x->metal, 1 },
            { "Roughness", &x->rough, 1 },   { "Emission Color", x->emission, 3 }, { "Transmission Weight", &x->transmission, 1 },
        };
        for (size_t k = 0; k < sizeof ins / sizeof ins[0]; k++) {
            int in = sock_in(NODE_BSDF_PRINCIPLED, ins[k].in);
            if (multiply_factor(t, bsdf, in, f, &src) >= 0) {
                memcpy(ins[k].out, f, sizeof(float) * (size_t)ins[k].n);
                bypass(t, bsdf, in, src);
            }
        }
    }
    Material tmp = *m;
    tmp.tree = t;
    io_pbr_from_material(&tmp, p);
    free(t);
}

static int export_material(Exp* e, int mi) {
    if (mi < 0 || mi >= e->s->material_count) return -1;
    if (e->mat_of[mi] != -2) return e->mat_of[mi];
    e->mat_of[mi] = -1;
    const Material* m = &e->s->materials[mi];
    IoPbr p;
    PbrExtra x;
    material_pbr(m, &p, &x);
    if (p.approximated) e->approx_materials++;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kbool(&w, "doubleSided", true);
    jw_kstr(&w, "name", m->name);
    // Emission (Blender: color * strength, the part above 1 in KHR_materials_emissive_strength)
    float ef[3];
    bool etex = p.emission_tex.path[0] != 0;
    for (int k = 0; k < 3; k++) ef[k] = (etex ? x.emission[k] : p.emission_color[k]) * p.emission_strength;
    float emax = fmaxf(ef[0], fmaxf(ef[1], ef[2]));
    float estrength = 1.0f;
    if (emax > 1.0f) {
        estrength = emax;
        for (int k = 0; k < 3; k++) ef[k] /= emax;
    }
    bool emissive = emax > 0.0f;
    // Alpha
    bool blend = !x.clip && (p.alpha_tex.path[0] || p.alpha < 1.0f || x.alpha < 1.0f);
    if (x.clip) {
        jw_kstr(&w, "alphaMode", "MASK");
        if (x.cutoff != 0.5f) jw_kfloat(&w, "alphaCutoff", x.cutoff);
    } else if (blend) {
        jw_kstr(&w, "alphaMode", "BLEND");
    }
    if (emissive) {
        jw_kfloats(&w, "emissiveFactor", ef, 3);
        if (etex) write_texture_info(e, &w, "emissiveTexture", &p.emission_tex, -1, 1, false);
    }
    if (p.normal_tex.path[0]) write_texture_info(e, &w, "normalTexture", &p.normal_tex, -1, p.normal_strength, true);
    // Extensions
    bool has_ext = (emissive && estrength > 1.0f) || p.ior != 1.5f || p.transmission > 0.0f || p.transmission_tex.path[0] ||
                   p.coat > 0.0f || p.sheen > 0.0f || p.specular_ior_level != 0.5f || p.specular_tint[0] != 1.0f ||
                   p.specular_tint[1] != 1.0f || p.specular_tint[2] != 1.0f;
    if (has_ext) {
        jw_key(&w, "extensions");
        jw_obj_begin(&w);
        if (emissive && estrength > 1.0f) {
            e->ext_emissive = true;
            jw_key(&w, "KHR_materials_emissive_strength");
            jw_obj_begin(&w);
            jw_kfloat(&w, "emissiveStrength", estrength);
            jw_obj_end(&w);
        }
        if (p.ior != 1.5f) {
            e->ext_ior = true;
            jw_key(&w, "KHR_materials_ior");
            jw_obj_begin(&w);
            jw_kfloat(&w, "ior", p.ior);
            jw_obj_end(&w);
        }
        if (p.transmission > 0.0f || p.transmission_tex.path[0]) {
            e->ext_transmission = true;
            jw_key(&w, "KHR_materials_transmission");
            jw_obj_begin(&w);
            jw_kfloat(&w, "transmissionFactor", p.transmission_tex.path[0] ? x.transmission : p.transmission);
            if (p.transmission_tex.path[0]) write_texture_info(e, &w, "transmissionTexture", &p.transmission_tex, -1, 1, false);
            jw_obj_end(&w);
        }
        if (p.coat > 0.0f) {
            e->ext_clearcoat = true;
            jw_key(&w, "KHR_materials_clearcoat");
            jw_obj_begin(&w);
            jw_kfloat(&w, "clearcoatFactor", p.coat);
            jw_kfloat(&w, "clearcoatRoughnessFactor", p.coat_roughness);
            jw_obj_end(&w);
        }
        if (p.sheen > 0.0f) {
            e->ext_sheen = true;
            jw_key(&w, "KHR_materials_sheen");
            jw_obj_begin(&w);
            float sc[3] = { p.sheen_tint[0] * p.sheen, p.sheen_tint[1] * p.sheen, p.sheen_tint[2] * p.sheen };
            jw_kfloats(&w, "sheenColorFactor", sc, 3);
            jw_kfloat(&w, "sheenRoughnessFactor", p.sheen_roughness);
            jw_obj_end(&w);
        }
        if (p.specular_ior_level != 0.5f || p.specular_tint[0] != 1.0f || p.specular_tint[1] != 1.0f || p.specular_tint[2] != 1.0f) {
            e->ext_specular = true; // Blender: the tint times twice the level, as the specular color
            jw_key(&w, "KHR_materials_specular");
            jw_obj_begin(&w);
            float sc[3];
            for (int k = 0; k < 3; k++) sc[k] = p.specular_tint[k] * p.specular_ior_level * 2.0f;
            jw_kfloats(&w, "specularColorFactor", sc, 3);
            jw_obj_end(&w);
        }
        jw_obj_end(&w);
    }
    // Metallic-roughness
    jw_key(&w, "pbrMetallicRoughness");
    jw_obj_begin(&w);
    float bc[4] = { p.base_color[0], p.base_color[1], p.base_color[2], p.alpha };
    if (p.base_color_tex.path[0]) memcpy(bc, x.base, sizeof x.base);
    if (p.alpha_tex.path[0]) bc[3] = x.alpha;
    if (x.clip && !p.alpha_tex.path[0]) bc[3] = p.alpha;
    if (bc[0] != 1.0f || bc[1] != 1.0f || bc[2] != 1.0f || bc[3] != 1.0f) jw_kfloats(&w, "baseColorFactor", bc, 4);
    if (p.base_color_tex.path[0]) write_texture_info(e, &w, "baseColorTexture", &p.base_color_tex, -1, 1, false);
    float metal = p.metallic_tex.path[0] ? x.metal : p.metallic, rough = p.roughness_tex.path[0] ? x.rough : p.roughness;
    jw_kfloat(&w, "metallicFactor", metal);
    jw_kfloat(&w, "roughnessFactor", rough);
    if (p.metallic_tex.path[0] || p.roughness_tex.path[0]) {
        const IoTexture* mt = p.metallic_tex.path[0] ? &p.metallic_tex : NULL;
        const IoTexture* rt = p.roughness_tex.path[0] ? &p.roughness_tex : NULL;
        bool same = mt && rt && strcmp(mt->path, rt->path) == 0 && mt->channel == 2 && rt->channel == 1;
        if (same) {
            write_texture_info(e, &w, "metallicRoughnessTexture", mt ? mt : rt, -1, 1, false);
        } else {
            // Blender combines the two into a new image: G = roughness, B = metallic (white where missing)
            int mw = 0, mh = 0, rw = 0, rh = 0;
            uint8_t* mp = mt ? png_read_rgba(mt->path, &mw, &mh, NULL, 0) : NULL;
            uint8_t* rp = rt ? png_read_rgba(rt->path, &rw, &rh, NULL, 0) : NULL;
            int W = mp ? mw : rw, H = mp ? mh : rh;
            uint8_t* out = (mp || rp) && W > 0 && H > 0 ? malloc((size_t)W * (size_t)H * 4) : NULL;
            if (out) {
                for (int y = 0; y < H; y++)
                    for (int xx = 0; xx < W; xx++) {
                        uint8_t* o = out + ((size_t)y * (size_t)W + (size_t)xx) * 4;
                        o[0] = o[1] = o[2] = o[3] = 255;
                        const struct { uint8_t* px; int w, h, ch, dst; } src[2] = {
                            { rp, rw, rh, rt ? rt->channel : 0, 1 }, { mp, mw, mh, mt ? mt->channel : 0, 2 }
                        };
                        for (int k = 0; k < 2; k++) {
                            if (!src[k].px) continue;
                            int sx = xx * src[k].w / W, sy = y * src[k].h / H;
                            const uint8_t* q = src[k].px + ((size_t)sy * (size_t)src[k].w + (size_t)sx) * 4;
                            int c = src[k].ch;
                            o[src[k].dst] = c >= 0 && c <= 3 ? q[c] : (uint8_t)((q[0] * 2126 + q[1] * 7152 + q[2] * 722) / 10000);
                        }
                    }
                char tmp_png[1100], name[160];
                snprintf(tmp_png, sizeof tmp_png, "%s/%s.mr.tmp.png", e->dir, e->stem);
                snprintf(name, sizeof name, "%.120s_metallic_roughness.png", m->name);
                for (char* c = name; *c; c++)
                    if (strchr("<>:\"/\\|?*", *c)) *c = '_';
                size_t len = 0;
                uint8_t* bytes = png_write_rgba(tmp_png, out, W, H) ? read_file(tmp_png, &len) : NULL;
                tl_remove_file(tmp_png);
                int img = bytes ? add_image_bytes(e, name, bytes, len, "image/png", NULL) : -1;
                free(bytes);
                IoTexture t = mt ? *mt : *rt;
                if (img >= 0) {
                    e->rep->images++;
                    write_texture_info(e, &w, "metallicRoughnessTexture", &t, img, 1, false);
                }
                free(out);
            } else {
                e->bad_images++;
            }
            free(mp);
            free(rp);
        }
    }
    jw_obj_end(&w);
    jw_obj_end(&w);
    int index = e->materials.count;
    if (!str_push(&e->materials, &w)) return -1;
    e->mat_of[mi] = index;
    e->rep->materials++;
    return index;
}

// --- Meshes ---------------------------------------------------------------------------------------

// Morph targets of an object's mesh: its shape keys after the Basis (not with Apply Deformation, which bakes them).
static int mesh_morphs(const Exp* e, const Object* o) {
    if (e->opt->apply_deform || o->type != OBJ_MESH || o->mesh < 0) return 0;
    const ShapeKeys* sk = e->s->meshes[o->mesh].sk;
    return sk && sk->count > 1 && sk->edit_key < 0 ? sk->count - 1 : 0;
}

// A key's offset at vertex v from sparse (vertex, offset) arrays.
static vec3 sparse_at(const uint32_t* vi, const vec3* d, uint32_t n, uint32_t v) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = (lo + hi) / 2;
        if (vi[mid] < v) lo = mid + 1;
        else hi = mid;
    }
    return lo < n && vi[lo] == v ? d[lo] : v3(0, 0, 0);
}

typedef struct VKey {
    uint32_t vert;
    float n[3], uv[2];
} VKey;

static uint64_t hash_vkey(const VKey* k) {
    uint64_t h = 1469598103934665603ull;
    const uint8_t* b = (const uint8_t*)k;
    for (size_t i = 0; i < sizeof *k; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

typedef struct SkinInfo {
    int* group_joint; // vertex group -> joint (-1)
    int neutral;      // joint of vertices without weights
    bool need_neutral;
} SkinInfo;

static int export_mesh(Exp* e, int oi, bool skinned, SkinInfo* si) {
    Object* o = &e->s->objects[oi];
    const Mesh* m = io_export_mesh(e->s, o, e->opt);
    if (!m || !m->face_count) return -1;
    int mats[TL_MAX_SLOTS];
    for (int k = 0; k < TL_MAX_SLOTS; k++) mats[k] = e->opt->materials ? object_material(o, k) : -1;
    if (!skinned)
        for (int i = 0; i < e->nmkeys; i++) {
            MeshKey* k = &e->mkeys[i];
            if (k->mesh == o->mesh && !k->skinned && m == &e->s->meshes[o->mesh] && memcmp(k->mats, mats, sizeof mats) == 0) return k->index;
        }
    const Mesh* base = &e->s->meshes[o->mesh];
    int nmorph = mesh_morphs(e, o);
    uint32_t** mvi = nmorph ? calloc((size_t)nmorph + 1, sizeof *mvi) : NULL; // the keys' offsets from the Basis
    vec3** md = nmorph ? calloc((size_t)nmorph + 1, sizeof *md) : NULL;
    uint32_t* mn = nmorph ? calloc((size_t)nmorph + 1, sizeof *mn) : NULL;
    if (nmorph && (!mvi || !md || !mn)) nmorph = 0;
    for (int k = 0; k <= nmorph && mvi; k++) mn[k] = shapekey_basis_offsets(base, k, &mvi[k], &md[k]);
    vec3* vn = mesh_smooth_face_count(m) ? malloc(sizeof *vn * ((size_t)m->loop_count + 1)) : NULL; // corner normals
    if (vn) mesh_corner_normals(m, vn);
    mat4 W = object_matrix(o), N = mat4_identity();
    if (skinned) { // positions in world space; normals by the inverse transpose
        mat4 inv;
        if (mat4_inverse(W, &inv))
            for (int c = 0; c < 3; c++)
                for (int r = 0; r < 3; r++) N.m[c * 4 + r] = inv.m[r * 4 + c];
    }
    // Triangles by glTF material
    uint32_t ntri = 0;
    for (uint32_t f = 0; f < m->face_count; f++) ntri += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    int gmat_of_slot[TL_MAX_SLOTS];
    for (int k = 0; k < TL_MAX_SLOTS; k++) gmat_of_slot[k] = mats[k] >= 0 ? export_material(e, mats[k]) : -1;
    int prim_mats[TL_MAX_SLOTS + 1], nprims = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        int slot = m->face_mat ? m->face_mat[f] : 0;
        if (slot >= o->slot_count) slot = o->slot_count > 0 ? o->slot_count - 1 : 0;
        int gm = o->slot_count > 0 ? gmat_of_slot[slot] : -1;
        bool seen = false;
        for (int p = 0; p < nprims && !seen; p++) seen = prim_mats[p] == gm;
        if (!seen && nprims < TL_MAX_SLOTS + 1) prim_mats[nprims++] = gm;
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "name", o->name);
    jw_key(&w, "primitives");
    jw_arr_begin(&w);
    uint32_t hcap = 1;
    while (hcap < ntri * 3 * 2 + 16) hcap <<= 1;
    uint32_t* table = malloc(sizeof(uint32_t) * hcap);
    VKey* keys = malloc(sizeof(VKey) * ((size_t)ntri * 3 + 1));
    uint32_t* idx = malloc(sizeof(uint32_t) * ((size_t)ntri * 3 + 1));
    float* pos = malloc(sizeof(float) * 3 * ((size_t)ntri * 3 + 1));
    float* nrm = malloc(sizeof(float) * 3 * ((size_t)ntri * 3 + 1));
    float* uvs = malloc(sizeof(float) * 2 * ((size_t)ntri * 3 + 1));
    uint8_t* j8 = skinned ? malloc(4 * ((size_t)ntri * 3 + 1)) : NULL;
    uint16_t* j16 = skinned ? malloc(sizeof(uint16_t) * 4 * ((size_t)ntri * 3 + 1)) : NULL;
    float* wts = skinned ? malloc(sizeof(float) * 4 * ((size_t)ntri * 3 + 1)) : NULL;
    bool ok = table && keys && idx && pos && nrm && uvs && (!skinned || (j8 && j16 && wts));
    for (int pi = 0; ok && pi < nprims; pi++) {
        int gm = prim_mats[pi];
        for (uint32_t i = 0; i < hcap; i++) table[i] = UINT32_MAX;
        uint32_t nv = 0, ni = 0;
        int maxj = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            int slot = m->face_mat ? m->face_mat[f] : 0;
            if (slot >= o->slot_count) slot = o->slot_count > 0 ? o->slot_count - 1 : 0;
            if ((o->slot_count > 0 ? gmat_of_slot[slot] : -1) != gm) continue;
            uint32_t s = m->face_start[f], c = m->face_size[f];
            if (c < 3) continue;
            vec3 fn = mesh_face_normal(m, f);
            for (uint32_t t = 1; t + 1 < c; t++) {
                uint32_t corners[3] = { s, s + t, s + t + 1 };
                for (int k = 0; k < 3; k++) {
                    uint32_t l = corners[k], v = m->loops[l];
                    VKey key;
                    memset(&key, 0, sizeof key);
                    key.vert = v;
                    vec3 n = vn && mesh_face_smooth(m, f) ? vn[l] : fn;
                    if (v3_dot(n, n) < 1e-12f) n = v3(0, 0, 1); // a degenerate face: up (Blender)
                    key.n[0] = n.x, key.n[1] = n.y, key.n[2] = n.z;
                    if (e->opt->uvs && mesh_has_uv(m)) key.uv[0] = m->uv[l][0], key.uv[1] = m->uv[l][1];
                    uint32_t h = (uint32_t)hash_vkey(&key) & (hcap - 1);
                    uint32_t at;
                    for (;;) {
                        uint32_t q = table[h];
                        if (q == UINT32_MAX) {
                            at = nv++;
                            table[h] = at;
                            keys[at] = key;
                            vec3 p = m->co[v];
                            vec3 nn = n;
                            if (skinned) {
                                p = mat4_mul_point(W, p);
                                nn = v3_norm(mat4_mul_dir(N, nn));
                            }
                            gltf_loc_out(p, pos + 3 * at);
                            gltf_loc_out(nn, nrm + 3 * at);
                            uvs[2 * at] = key.uv[0];
                            uvs[2 * at + 1] = 1.0f - key.uv[1];
                            if (skinned) {
                                // The 4 largest weights of bones in the skin, normalized
                                int jj[4] = { 0 };
                                float ww[4] = { 0 };
                                int cnt = 0;
                                for (int g = 0; g < m->vgroup_count; g++) {
                                    float wt = m->vgroups[g].w[v];
                                    if (wt <= 0.0001f || si->group_joint[g] < 0) continue;
                                    int ins = cnt < 4 ? cnt++ : 4;
                                    if (ins == 4 && wt <= ww[3]) continue;
                                    if (ins == 4) ins = 3;
                                    while (ins > 0 && ww[ins - 1] < wt) {
                                        ww[ins] = ww[ins - 1];
                                        jj[ins] = jj[ins - 1];
                                        ins--;
                                    }
                                    ww[ins] = wt;
                                    jj[ins] = si->group_joint[g];
                                }
                                float sum = ww[0] + ww[1] + ww[2] + ww[3];
                                if (sum <= 0.0f) {
                                    jj[0] = si->neutral;
                                    ww[0] = 1.0f;
                                    sum = 1.0f;
                                    si->need_neutral = true;
                                }
                                for (int q2 = 0; q2 < 4; q2++) {
                                    wts[4 * at + q2] = ww[q2] / sum;
                                    j16[4 * at + q2] = (uint16_t)jj[q2];
                                    if (jj[q2] > maxj) maxj = jj[q2];
                                }
                            }
                            break;
                        }
                        if (memcmp(&keys[q], &key, sizeof key) == 0) {
                            at = q;
                            break;
                        }
                        h = (h + 1) & (hcap - 1);
                    }
                    idx[ni++] = at;
                }
            }
        }
        if (!ni) continue;
        jw_obj_begin(&w);
        jw_key(&w, "attributes");
        jw_obj_begin(&w);
        jw_kint(&w, "POSITION", add_accessor(e, pos, (int)nv, 3, GLTF_FLOAT, GLTF_ARRAY_BUFFER, true));
        if (e->opt->normals) jw_kint(&w, "NORMAL", add_accessor(e, nrm, (int)nv, 3, GLTF_FLOAT, GLTF_ARRAY_BUFFER, false));
        if (e->opt->uvs && mesh_has_uv(m)) jw_kint(&w, "TEXCOORD_0", add_accessor(e, uvs, (int)nv, 2, GLTF_FLOAT, GLTF_ARRAY_BUFFER, false));
        if (skinned) {
            int ja;
            if (maxj < 256) {
                for (uint32_t i = 0; i < nv * 4; i++) j8[i] = (uint8_t)j16[i];
                ja = add_accessor(e, j8, (int)nv, 4, GLTF_UNSIGNED_BYTE, GLTF_ARRAY_BUFFER, false);
            } else {
                ja = add_accessor(e, j16, (int)nv, 4, GLTF_UNSIGNED_SHORT, GLTF_ARRAY_BUFFER, false);
            }
            jw_kint(&w, "JOINTS_0", ja);
            jw_kint(&w, "WEIGHTS_0", add_accessor(e, wts, (int)nv, 4, GLTF_FLOAT, GLTF_ARRAY_BUFFER, false));
        }
        jw_obj_end(&w);
        int ia;
        if (nv < 65535) {
            uint16_t* i16 = malloc(sizeof(uint16_t) * ni);
            if (!i16) {
                ok = false;
                break;
            }
            for (uint32_t i = 0; i < ni; i++) i16[i] = (uint16_t)idx[i];
            ia = add_accessor(e, i16, (int)ni, 1, GLTF_UNSIGNED_SHORT, GLTF_ELEMENT_ARRAY_BUFFER, false);
            free(i16);
        } else {
            ia = add_accessor(e, idx, (int)ni, 1, GLTF_UNSIGNED_INT, GLTF_ELEMENT_ARRAY_BUFFER, false);
        }
        jw_kint(&w, "indices", ia);
        if (nmorph) { // morph targets: each key's offset (from its relative key; Absolute mode: from the Basis)
            jw_key(&w, "targets");
            jw_arr_begin(&w);
            float* tp = malloc(sizeof(float) * 3 * ((size_t)nv + 1));
            for (int t = 0; t < nmorph && tp; t++) {
                const ShapeKeys* sk = base->sk;
                int k = t + 1, r = sk->use_relative ? sk->keys[k].relative : 0;
                for (uint32_t i = 0; i < nv; i++) {
                    uint32_t v = keys[i].vert;
                    vec3 d = v3_sub(sparse_at(mvi[k], md[k], mn[k], v), r > 0 && r < sk->count ? sparse_at(mvi[r], md[r], mn[r], v) : v3(0, 0, 0));
                    if (skinned) d = mat4_mul_dir(W, d);
                    gltf_loc_out(d, tp + 3 * i);
                }
                jw_obj_begin(&w);
                jw_kint(&w, "POSITION", add_accessor(e, tp, (int)nv, 3, GLTF_FLOAT, GLTF_ARRAY_BUFFER, true));
                jw_obj_end(&w);
            }
            free(tp);
            jw_arr_end(&w);
        }
        if (gm >= 0) jw_kint(&w, "material", gm);
        jw_obj_end(&w);
        e->rep->vertices += (int)nv;
        e->rep->faces += (int)ni / 3;
    }
    jw_arr_end(&w);
    if (nmorph) { // the values as the default weights, the key names as Blender writes them
        jw_key(&w, "weights");
        jw_arr_begin(&w);
        for (int t = 0; t < nmorph; t++) jw_float(&w, base->sk->keys[t + 1].value);
        jw_arr_end(&w);
        jw_key(&w, "extras");
        jw_obj_begin(&w);
        jw_key(&w, "targetNames");
        jw_arr_begin(&w);
        for (int t = 0; t < nmorph; t++) jw_str(&w, base->sk->keys[t + 1].name);
        jw_arr_end(&w);
        jw_obj_end(&w);
        e->rep->shape_keys += nmorph;
    }
    jw_obj_end(&w);
    for (int k = 0; mvi && k <= nmorph; k++) {
        free(mvi[k]);
        free(md[k]);
    }
    free(mvi);
    free(md);
    free(mn);
    free(table);
    free(keys);
    free(idx);
    free(pos);
    free(nrm);
    free(uvs);
    free(j8);
    free(j16);
    free(wts);
    free(vn);
    if (!ok || e->bin.fail) {
        jw_free(&w);
        return -1;
    }
    int index = e->meshes.count;
    if (!str_push(&e->meshes, &w)) return -1;
    e->rep->meshes++;
    if (!skinned && grow((void**)&e->mkeys, &e->capmkeys, e->nmkeys + 1, sizeof(MeshKey))) {
        MeshKey* k = &e->mkeys[e->nmkeys++];
        k->mesh = o->mesh;
        memcpy(k->mats, mats, sizeof mats);
        k->skinned = false;
        k->index = index;
    }
    return index;
}

// --- Cameras and lights ------------------------------------------------------------------------------

static int export_camera(Exp* e, const Object* o) {
    const RenderSettings* r = &e->s->render;
    float aspect = r->res_y > 0 ? (float)r->res_x / (float)r->res_y : 1.0f;
    const CameraSettings* cs = &o->cam; // camera.h: the render frame's angles or half sizes (the sensor fit counts)
    CameraView cv;
    camera_view_params(cs, o->cam_lens_mm, r->res_x > 0 ? r->res_x : 1920, r->res_y > 0 ? r->res_y : 1080, &cv);
    bool ortho = cs->type == CAM_ORTHO;
    if (cs->type == CAM_PANO || cs->shift_x != 0.0f || cs->shift_y != 0.0f)
        io_report_warn(e->rep, TR("Câmera %s: o glTF não guarda panorâmicas nem deslocamento"), o->name);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "name", o->name);
    jw_kstr(&w, "type", ortho ? "orthographic" : "perspective");
    jw_key(&w, ortho ? "orthographic" : "perspective");
    jw_obj_begin(&w);
    if (ortho) {
        jw_kfloat(&w, "xmag", cv.half_w);
        jw_kfloat(&w, "ymag", cv.half_h);
    } else {
        jw_kfloat(&w, "aspectRatio", aspect);
        jw_kfloat(&w, "yfov", (float)(2.0 * atan(cv.half_h)));
    }
    jw_kfloat(&w, "zfar", cs->clip_end);
    jw_kfloat(&w, "znear", cs->clip_start);
    jw_obj_end(&w);
    jw_obj_end(&w);
    int index = e->cameras.count;
    if (!str_push(&e->cameras, &w)) return -1;
    e->rep->cameras++;
    return index;
}

static int export_light(Exp* e, const Object* o) {
    if (o->light_type == LIGHT_AREA) {
        e->area_lights++;
        return -1;
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kfloats(&w, "color", o->light_color, 3);
    float intensity = o->light_type == LIGHT_SUN ? o->light_power_w * GLTF_WATTS_TO_LUMENS
                                                 : o->light_power_w / (4.0f * TL_PI) * GLTF_WATTS_TO_LUMENS;
    jw_kfloat(&w, "intensity", intensity);
    jw_kstr(&w, "name", o->name);
    if (o->light_type == LIGHT_SPOT) {
        jw_key(&w, "spot");
        jw_obj_begin(&w);
        float outer = o->light_spot_size * 0.5f;
        jw_kfloat(&w, "innerConeAngle", outer - outer * o->light_spot_blend);
        jw_kfloat(&w, "outerConeAngle", outer);
        jw_obj_end(&w);
    }
    jw_kstr(&w, "type", o->light_type == LIGHT_SUN ? "directional" : o->light_type == LIGHT_SPOT ? "spot" : "point");
    jw_obj_end(&w);
    int index = e->lights.count;
    if (!str_push(&e->lights, &w)) return -1;
    e->ext_lights = true;
    e->rep->lights++;
    return index;
}

// --- Skins ------------------------------------------------------------------------------------------

// The skins: every bone of an armature a joint, the inverse bind matrices from the rest pose (and the neutral bone).
static bool write_skins(Exp* e) {
    for (int oi = 0; oi < e->s->object_count; oi++) {
        if (e->skin_of[oi] != -3) continue; // -3: used, not written yet
        const Armature* a = object_armature_c(e->s, &e->s->objects[oi]);
        int nb = a ? a->bone_count : 0;
        int nj = nb + (e->neutral_of[oi] >= 0 ? 1 : 0);
        int* list = malloc(sizeof(int) * ((size_t)(nj + e->nxj) + 1));
        float* ibm = malloc(sizeof(float) * 16 * ((size_t)(nj + e->nxj) + 1));
        if (!ibm || !list) {
            free(ibm), free(list);
            return false;
        }
        for (int j = 0; j < nj; j++) list[j] = j < nb ? e->joint_of[oi][j] : e->neutral_of[oi];
        for (int k = 0; k < e->nxj; k++) // the tails of the VRM springs
            if (e->en[e->xjoint[k]].arm_object == oi) list[nj++] = e->xjoint[k];
        JsonWriter w;
        jw_init(&w);
        jw_obj_begin(&w);
        jw_key(&w, "joints");
        jw_arr_begin(&w);
        for (int j = 0; j < nj; j++) {
            int en = list[j];
            jw_int(&w, en);
            mat4 g = gltf_matrix_out(e->en[en].bind), inv;
            if (!mat4_inverse(g, &inv)) inv = mat4_identity();
            memcpy(ibm + 16 * j, inv.m, sizeof inv.m);
        }
        jw_arr_end(&w);
        jw_kint(&w, "inverseBindMatrices", add_accessor(e, ibm, nj, 16, GLTF_FLOAT, 0, false));
        jw_kstr(&w, "name", e->s->objects[oi].name);
        jw_obj_end(&w);
        free(ibm);
        free(list);
        e->skin_of[oi] = e->skins.count;
        if (!str_push(&e->skins, &w)) return false;
    }
    return true;
}

// --- VRM spring bones (VRMC_springBone, io_gltf_vrm.c) ----------------------------------------------

static float exp_scale(mat4 m) { return cbrtf(fabsf(mat4_det3(m))) + 1e-12f; }

// A point of a bone (arm space along its Y, length l) in its joint's frame: the joint's world is the bone's times the
// axis correction, so the bone's Y is the inverse correction of it.
static vec3 joint_local_y(float l) { return mat4_mul_point(mat4_from_quat(GLTF_QX90), v3(0, l, 0)); }

static float bone_rest_len(const Bone* b) { return v3_len(v3_sub(b->tail, b->head)); }

// The node after the last bone of a spring (a VRM joint is a point: the last one is the spring's tail): a child bone
// starting at its tail, else a new joint there, in the armature's skin.
static int spring_tail_node(Exp* e, int oi, const Armature* a, int b) {
    float len = bone_rest_len(&a->bones[b]);
    for (int k = 0; k < a->bone_count; k++)
        if (a->bones[k].parent == b && v3_len(v3_sub(a->bones[k].head, a->bones[b].tail)) <= 0.01f * len + 1e-6f) return e->joint_of[oi][k];
    if (!grow((void**)&e->xjoint, &e->capxj, e->nxj + 1, sizeof(int))) return -1;
    int n = new_enode(e);
    if (n < 0) return -1;
    e->xjoint[e->nxj++] = n;
    const ENode* j = &e->en[e->joint_of[oi][b]];
    ENode* t = &e->en[n];
    t->arm_object = oi;
    t->parent = e->joint_of[oi][b];
    snprintf(t->name, sizeof t->name, "%.*s_end", TL_NAME_LEN - 5, a->bones[b].name);
    vec3 y = joint_local_y(len);
    t->world = t->child_frame = mat4_mul(j->world, mat4_translate(y));
    t->bind = mat4_mul(j->bind, mat4_translate(y));
    return n;
}

static int first_sim_child(const Armature* a, int b) {
    for (int k = 0; k < a->bone_count; k++)
        if (a->bones[k].parent == b && a->bones[k].dyn.enabled && bone_rest_len(&a->bones[k]) > 1e-6f) return k;
    return -1;
}

// The springs of every exported armature (a chain of simulated bones each, through the first simulated child; the
// others start springs of their own), its collider bones (capsules, spheres when shorter than their radius) in one
// group per armature. Before the skins: the springs' tails may add joints.
static bool export_vrm(Exp* e) {
    Scene* s = e->s;
    int no = s->object_count, ncol = 0, nsprings = 0;
    int* group_of = malloc(sizeof(int) * ((size_t)no + 1));
    if (!group_of) return false;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "specVersion", "1.0");
    jw_key(&w, "colliders");
    jw_arr_begin(&w);
    for (int oi = 0; oi < no; oi++) {
        group_of[oi] = -1;
        const Armature* a = e->exported[oi] && e->joint_of[oi] ? object_armature_c(s, &s->objects[oi]) : NULL;
        for (int b = 0; a && b < a->bone_count; b++) {
            const BoneDynamics* d = &a->bones[b].dyn;
            if (!d->collider || d->enabled || d->radius <= 0 || e->joint_of[oi][b] < 0) continue;
            const ENode* en = &e->en[e->joint_of[oi][b]];
            float r = d->radius * exp_scale(object_matrix(&s->objects[oi])) / exp_scale(en->world), len = bone_rest_len(&a->bones[b]);
            float zero[3] = { 0, 0, 0 }, tail[3];
            gltf_loc_out(joint_local_y(len), tail);
            jw_obj_begin(&w);
            jw_kint(&w, "node", e->joint_of[oi][b]);
            jw_key(&w, "shape");
            jw_obj_begin(&w);
            jw_key(&w, len <= 0.05f * d->radius ? "sphere" : "capsule");
            jw_obj_begin(&w);
            jw_kfloats(&w, "offset", zero, 3);
            jw_kfloat(&w, "radius", r);
            if (len > 0.05f * d->radius) jw_kfloats(&w, "tail", tail, 3);
            jw_obj_end(&w);
            jw_obj_end(&w);
            jw_obj_end(&w);
            if (group_of[oi] < 0) group_of[oi] = -2 - ncol; // its first collider, until the groups are numbered
            ncol++;
        }
    }
    jw_arr_end(&w);
    jw_key(&w, "colliderGroups");
    jw_arr_begin(&w);
    for (int oi = 0, next = 0; oi < no; oi++) {
        if (group_of[oi] == -1) continue;
        int first = -2 - group_of[oi], count = 0;
        const Armature* a = object_armature_c(s, &s->objects[oi]);
        for (int b = 0; b < a->bone_count; b++) {
            const BoneDynamics* d = &a->bones[b].dyn;
            count += d->collider && !d->enabled && d->radius > 0 && e->joint_of[oi][b] >= 0;
        }
        jw_obj_begin(&w);
        jw_kstr(&w, "name", s->objects[oi].name);
        jw_key(&w, "colliders");
        jw_arr_begin(&w);
        for (int k = 0; k < count; k++) jw_int(&w, first + k);
        jw_arr_end(&w);
        jw_obj_end(&w);
        group_of[oi] = next++;
    }
    jw_arr_end(&w);
    jw_key(&w, "springs");
    jw_arr_begin(&w);
    bool ok = true;
    for (int oi = 0; oi < no && ok; oi++) {
        const Armature* a = e->exported[oi] && e->joint_of[oi] ? object_armature_c(s, &s->objects[oi]) : NULL;
        float ws = a ? exp_scale(object_matrix(&s->objects[oi])) : 1.0f;
        for (int b = 0; a && b < a->bone_count && ok; b++) {
            const Bone* bo = &a->bones[b];
            if (!bo->dyn.enabled || bone_rest_len(bo) <= 1e-6f) continue;
            int p = bo->parent;
            if (p >= 0 && a->bones[p].dyn.enabled && first_sim_child(a, p) == b) continue; // inside a spring
            jw_obj_begin(&w);
            jw_kstr(&w, "name", bo->name);
            jw_key(&w, "joints");
            jw_arr_begin(&w);
            int last = b;
            for (int cur = b, guard = 0; cur >= 0 && guard <= a->bone_count; cur = first_sim_child(a, cur), guard++) {
                const Bone* cb = &a->bones[cur];
                VrmJoint j;
                gltf_vrm_dynamics_to_joint(&cb->dyn, bone_rest_len(cb) * ws, &j);
                j.hit_radius *= ws / exp_scale(e->en[e->joint_of[oi][cur]].world);
                if (cb->dyn.mode == BSIM_JIGGLE) e->vrm_jiggle++;
                jw_obj_begin(&w);
                jw_kint(&w, "node", e->joint_of[oi][cur]);
                jw_kfloat(&w, "hitRadius", j.hit_radius);
                jw_kfloat(&w, "stiffness", j.stiffness);
                jw_kfloat(&w, "gravityPower", j.gravity_power);
                jw_kfloats(&w, "gravityDir", j.gravity_dir, 3);
                jw_kfloat(&w, "dragForce", j.drag);
                jw_obj_end(&w);
                last = cur;
            }
            int tail = spring_tail_node(e, oi, a, last);
            ok = tail >= 0;
            jw_obj_begin(&w);
            jw_kint(&w, "node", tail);
            jw_obj_end(&w);
            jw_arr_end(&w);
            if (bo->dyn.collide_bones && group_of[oi] >= 0) {
                jw_key(&w, "colliderGroups");
                jw_arr_begin(&w);
                jw_int(&w, group_of[oi]);
                jw_arr_end(&w);
            }
            if (bo->dyn.inertia < 0.5f) jw_kint(&w, "center", e->node_of[oi]); // the armature's motion does not swing it
            jw_obj_end(&w);
            nsprings++;
        }
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    free(group_of);
    if (!ok || w.fail) {
        jw_free(&w);
        return false;
    }
    if (nsprings) {
        e->vrm = w.buf;
        w.buf = NULL;
    }
    jw_free(&w);
    return true;
}

// --- Animation --------------------------------------------------------------------------------------

typedef struct Group {
    char name[TL_ACTION_NAME_LEN];
    int start, end;
} Group;

static bool object_animated(const Scene* s, const Object* o) {
    for (int l = 0; l < s->layer_count; l++)
        if (o->layer_action[l] >= 0) return true;
    return o->anim_graph >= 0 && o->anim_graph_on;
}

// The group (glTF animation) of a node: the action of its object (joints: their armature's).
static int node_group(const Exp* e, const ENode* n, const Group* g, int ng) {
    int oi = n->object >= 0 ? n->object : n->arm_object;
    if (oi < 0) return -1;
    const Object* o = &e->s->objects[oi];
    const Action* a = scene_action_c(e->s, o->layer_action[0]);
    char name[TL_ACTION_NAME_LEN];
    if (a) snprintf(name, sizeof name, "%s", a->name);
    else if (object_animated(e->s, o)) snprintf(name, sizeof name, "%.50sAction", o->name);
    else snprintf(name, sizeof name, "Animation");
    for (int i = 0; i < ng; i++)
        if (strcmp(g[i].name, name) == 0) return i;
    return -1;
}

static void node_sample(const Exp* e, const ENode* n, float out[10]) {
    mat4 world, parent;
    const Scene* s = e->s;
    if (n->bone >= 0 || (n->object < 0 && n->arm_object >= 0)) {
        const Object* ao = &s->objects[n->arm_object];
        const Armature* a = object_armature_c(s, ao);
        mat4 aw = object_matrix(ao), B = axis_correction();
        if (n->bone >= 0) {
            world = mat4_mul(mat4_mul(aw, a->bones[n->bone].pose), B);
            int p = a->bones[n->bone].parent;
            parent = p >= 0 ? mat4_mul(mat4_mul(aw, a->bones[p].pose), B) : aw;
        } else {
            world = mat4_mul(aw, B);
            parent = aw;
        }
    } else {
        const Object* o = &s->objects[n->object];
        world = object_matrix(o);
        if (o->type == OBJ_CAMERA || o->type == OBJ_LIGHT) world = mat4_mul(world, axis_correction());
        parent = mat4_identity();
        if (n->parent >= 0) {
            const ENode* p = &e->en[n->parent];
            if (p->bone >= 0) {
                const Object* ao = &s->objects[p->arm_object];
                const Armature* a = object_armature_c(s, ao);
                parent = mat4_mul(mat4_mul(object_matrix(ao), a->bones[p->bone].pose), axis_correction());
            } else if (p->object >= 0) {
                const Object* po = &s->objects[p->object];
                parent = object_matrix(po);
                if (po->type == OBJ_CAMERA || po->type == OBJ_LIGHT) parent = mat4_mul(parent, axis_correction());
            }
        }
    }
    local_trs(parent, world, out, out + 3, out + 7);
}

static bool export_animations(Exp* e) {
    Scene* s = e->s;
    // Groups: one per action (and the nodes animated without one)
    Group* groups = calloc((size_t)s->object_count + 2, sizeof(Group));
    if (!groups) return false;
    int ng = 0;
    int fs, fe, step;
    io_export_frames(s, e->opt, &fs, &fe, &step);
    bool custom_range = e->opt->frame_end >= e->opt->frame_start;
    for (int oi = 0; oi < s->object_count; oi++) {
        if (!e->exported[oi]) continue;
        const Object* o = &s->objects[oi];
        const Action* a = scene_action_c(s, o->layer_action[0]);
        char name[TL_ACTION_NAME_LEN];
        if (a) snprintf(name, sizeof name, "%s", a->name);
        else if (object_animated(s, o)) snprintf(name, sizeof name, "%.50sAction", o->name);
        else continue;
        bool seen = false;
        for (int i = 0; i < ng && !seen; i++) seen = strcmp(groups[i].name, name) == 0;
        if (seen) continue;
        Group* g = &groups[ng++];
        snprintf(g->name, sizeof g->name, "%s", name);
        g->start = fs;
        g->end = fe;
        float a0, a1;
        if (!custom_range && a && action_key_range(a, &a0, &a1)) {
            action_clip_range(a, &a0, &a1);
            g->start = (int)floorf(a0);
            g->end = (int)ceilf(a1);
        }
        if (g->end < g->start) g->end = g->start;
    }
    // The nodes moved by constraints, drivers or parents without an action of their own: one more group
    Group* rest = &groups[ng];
    snprintf(rest->name, sizeof rest->name, "Animation");
    rest->start = fs;
    rest->end = fe;
    int all = ng + 1;
    int f0 = INT32_MAX, f1 = INT32_MIN;
    for (int i = 0; i < all; i++) {
        if (groups[i].start < f0) f0 = groups[i].start;
        if (groups[i].end > f1) f1 = groups[i].end;
    }
    if (f1 < f0) {
        free(groups);
        return true;
    }
    int nf = (f1 - f0) / step + 1;
    if (nf > 100000) nf = 100000;
    // Without bake only the base layer plays (no other layers, no AnimGraph); constraints and drivers always apply
    AnimLayer saved_layers[TL_MAX_ANIM_LAYERS];
    memcpy(saved_layers, s->layers, sizeof saved_layers);
    bool* saved_graph = calloc((size_t)s->object_count + 1, sizeof(bool));
    Object* saved_ob = malloc(sizeof(Object) * ((size_t)s->object_count + 1));
    Bone** saved_bones = calloc((size_t)s->armature_cap + 1, sizeof *saved_bones);
    float* saved_props = malloc(sizeof(float) * ((size_t)s->rig.prop_count + 1));
    float** saved_sk = calloc((size_t)s->mesh_cap + 1, sizeof *saved_sk);
    bool ok = saved_graph && saved_ob && saved_bones && saved_props && saved_sk;
    for (int i = 0; ok && i < e->nen; i++) {
        e->en[i].samples = malloc(sizeof(float) * 10 * (size_t)nf);
        if (!e->en[i].samples) ok = false;
        if (e->en[i].morphs) {
            e->en[i].wsamples = malloc(sizeof(float) * (size_t)e->en[i].morphs * (size_t)nf);
            if (!e->en[i].wsamples) ok = false;
        }
    }
    if (ok) {
        memcpy(saved_ob, s->objects, sizeof(Object) * (size_t)s->object_count);
        for (int a = 0; a < s->armature_cap; a++) {
            if (!s->armatures[a].used || !s->armatures[a].bone_count) continue;
            saved_bones[a] = malloc(sizeof(Bone) * (size_t)s->armatures[a].bone_count);
            if (saved_bones[a]) memcpy(saved_bones[a], s->armatures[a].bones, sizeof(Bone) * (size_t)s->armatures[a].bone_count);
        }
        for (int p = 0; p < s->rig.prop_count; p++) saved_props[p] = s->rig.props[p].value;
        for (int mi = 0; mi < s->mesh_cap; mi++) { // shape key values and evaluation times
            const ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
            if (!sk) continue;
            saved_sk[mi] = malloc(sizeof(float) * ((size_t)sk->count + 1));
            if (!saved_sk[mi]) continue;
            for (int k = 0; k < sk->count; k++) saved_sk[mi][k] = sk->keys[k].value;
            saved_sk[mi][sk->count] = sk->eval_time;
        }
        if (!e->opt->bake) {
            for (int l = 1; l < s->layer_count; l++) {
                if (!s->layers[l].mute) e->no_bake_layers++;
                s->layers[l].mute = true;
            }
            for (int i = 0; i < s->object_count; i++) {
                saved_graph[i] = s->objects[i].anim_graph_on;
                if (s->objects[i].anim_graph_on) e->no_bake_layers++;
                s->objects[i].anim_graph_on = false;
            }
        }
        for (int fi = 0; fi < nf; fi++) {
            float frame = (float)(f0 + fi * step);
            anim_evaluate_scene(s, frame);
            scene_update_world(s); // the rig graph: poses, constraints, drivers
            for (int i = 0; i < e->nen; i++) node_sample(e, &e->en[i], e->en[i].samples + 10 * fi);
            for (int i = 0; i < e->nen; i++) { // morph weights: the keys' slot weights (values, Absolute interpolation)
                ENode* en = &e->en[i];
                if (!en->morphs) continue;
                const Mesh* bm = &s->meshes[s->objects[en->object].mesh];
                float wbuf[1001];
                float* wv = bm->sk->count <= 1001 ? wbuf : malloc(sizeof(float) * (size_t)bm->sk->count);
                if (!wv) continue;
                shapekeys_slot_weights(bm, wv);
                for (int t = 0; t < en->morphs; t++) en->wsamples[(size_t)fi * (size_t)en->morphs + (size_t)t] = wv[t + 1];
                if (wv != wbuf) free(wv);
            }
        }
        e->frames = nf;
    }
    // Restore the scene
    if (saved_ob && ok) {
        for (int i = 0; i < s->object_count; i++) {
            s->objects[i].loc = saved_ob[i].loc;
            s->objects[i].rot = saved_ob[i].rot;
            s->objects[i].scale = saved_ob[i].scale;
            if (!e->opt->bake) s->objects[i].anim_graph_on = saved_graph[i];
        }
        memcpy(s->layers, saved_layers, sizeof saved_layers);
        for (int a = 0; a < s->armature_cap; a++) {
            if (!saved_bones[a]) continue;
            for (int b = 0; b < s->armatures[a].bone_count; b++) {
                Bone* bn = &s->armatures[a].bones[b];
                bn->loc = saved_bones[a][b].loc;
                memcpy(bn->quat, saved_bones[a][b].quat, sizeof bn->quat);
                bn->scale = saved_bones[a][b].scale;
                bn->bbone_pose = saved_bones[a][b].bbone_pose;
                memcpy(bn->cons, saved_bones[a][b].cons, sizeof bn->cons);
            }
        }
        for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = saved_props[p];
        for (int mi = 0; mi < s->mesh_cap; mi++) {
            ShapeKeys* sk = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
            if (!sk || !saved_sk[mi]) continue;
            for (int k = 0; k < sk->count; k++) sk->keys[k].value = saved_sk[mi][k];
            sk->eval_time = saved_sk[mi][sk->count];
        }
        scene_update_world(s);
        for (int a = 0; a < s->armature_cap; a++)
            if (s->armatures[a].used) armature_update(&s->armatures[a]);
    }
    for (int a = 0; a < s->armature_cap; a++) free(saved_bones[a]);
    free(saved_bones);
    free(saved_props);
    for (int mi = 0; saved_sk && mi < s->mesh_cap; mi++) free(saved_sk[mi]);
    free(saved_sk);
    free(saved_ob);
    free(saved_graph);
    // Channels
    for (int gi = 0; ok && gi < all; gi++) {
        Group* g = &groups[gi];
        int a0 = (g->start - f0) / step, a1 = (g->end - f0) / step;
        if (a0 < 0) a0 = 0;
        if (a1 >= nf) a1 = nf - 1;
        int n = a1 - a0 + 1;
        if (n <= 0) continue;
        JsonWriter w;
        jw_init(&w);
        jw_obj_begin(&w);
        jw_key(&w, "channels");
        jw_arr_begin(&w);
        JsonWriter sw; // samplers, written after
        jw_init(&sw);
        jw_arr_begin(&sw);
        int nsamp = 0;
        float* times = malloc(sizeof(float) * (size_t)n);
        float* vals = malloc(sizeof(float) * 4 * (size_t)n);
        int time_acc = -1, time2_acc = -1;
        if (!times || !vals) ok = false;
        for (int i = 0; ok && i < n; i++) times[i] = (float)(f0 + (a0 + i) * step) / (s->fps > 0 ? s->fps : 24.0f);
        for (int ni = 0; ok && ni < e->nen; ni++) {
            ENode* en = &e->en[ni];
            int grp = node_group(e, en, groups, ng);
            if (grp < 0) grp = ng; // no action: the "Animation" group if it moves at all
            if (grp != gi) continue;
            if (en->morphs && en->wsamples) { // the shape key values: one "weights" channel
                int nm = en->morphs;
                bool varies = false;
                for (int i = 1; i < n && !varies; i++)
                    for (int t = 0; t < nm; t++)
                        if (fabsf(en->wsamples[(size_t)(a0 + i) * (size_t)nm + (size_t)t] - en->wsamples[(size_t)a0 * (size_t)nm + (size_t)t]) > 1e-6f)
                            varies = true;
                if (varies) {
                    if (time_acc < 0) time_acc = add_accessor(e, times, n, 1, GLTF_FLOAT, 0, true);
                    int out_acc = add_accessor(e, en->wsamples + (size_t)a0 * (size_t)nm, n * nm, 1, GLTF_FLOAT, 0, false);
                    jw_obj_begin(&sw);
                    jw_kint(&sw, "input", time_acc);
                    jw_kstr(&sw, "interpolation", "LINEAR");
                    jw_kint(&sw, "output", out_acc);
                    jw_obj_end(&sw);
                    jw_obj_begin(&w);
                    jw_kint(&w, "sampler", nsamp++);
                    jw_key(&w, "target");
                    jw_obj_begin(&w);
                    jw_kint(&w, "node", ni);
                    jw_kstr(&w, "path", "weights");
                    jw_obj_end(&w);
                    jw_obj_end(&w);
                }
            }
            bool joint = en->arm_object >= 0 && en->object < 0;
            if (en->skinned) continue; // glTF ignores the transform of a skinned mesh
            for (int path = 0; path < 3; path++) {
                int comps = path == 1 ? 4 : 3, off = path == 0 ? 0 : path == 1 ? 3 : 7;
                const float* st = path == 0 ? en->t : path == 1 ? en->r : en->s;
                bool varies = false, differs = false;
                const float* first = en->samples + 10 * a0 + off;
                for (int i = 0; i < n; i++) {
                    const float* v = en->samples + 10 * (a0 + i) + off;
                    float sign = 1.0f;
                    if (comps == 4 && v[0] * first[0] + v[1] * first[1] + v[2] * first[2] + v[3] * first[3] < 0) sign = -1.0f;
                    for (int k = 0; k < comps; k++) {
                        if (fabsf(v[k] * sign - first[k]) > 1e-6f) varies = true;
                    }
                }
                float ss = 1.0f;
                if (comps == 4 && first[0] * st[0] + first[1] * st[1] + first[2] * st[2] + first[3] * st[3] < 0) ss = -1.0f;
                for (int k = 0; k < comps; k++)
                    if (fabsf(first[k] * ss - st[k]) > 1e-6f) differs = true;
                // Joints of an animated armature keep every channel (Blender's "keep armature animation")
                if (!varies && !differs && !(joint && gi < ng)) continue;
                if (gi == ng && !varies) continue;
                int count = varies ? n : 2;
                float prev[4] = { 0 };
                for (int i = 0; i < count; i++) {
                    const float* v = en->samples + 10 * (a0 + (varies ? i : 0)) + off;
                    float sign = 1.0f;
                    if (comps == 4 && i > 0 && v[0] * prev[0] + v[1] * prev[1] + v[2] * prev[2] + v[3] * prev[3] < 0) sign = -1.0f;
                    for (int k = 0; k < comps; k++) vals[i * comps + k] = v[k] * sign;
                    if (comps == 4) memcpy(prev, vals + i * comps, sizeof prev);
                }
                int in_acc;
                if (varies) {
                    if (time_acc < 0) time_acc = add_accessor(e, times, n, 1, GLTF_FLOAT, 0, true);
                    in_acc = time_acc;
                } else {
                    if (time2_acc < 0) {
                        float t2[2] = { times[0], times[n - 1] };
                        time2_acc = add_accessor(e, t2, 2, 1, GLTF_FLOAT, 0, true);
                    }
                    in_acc = time2_acc;
                }
                int out_acc = add_accessor(e, vals, count, comps, GLTF_FLOAT, 0, false);
                jw_obj_begin(&sw);
                jw_kint(&sw, "input", in_acc);
                jw_kstr(&sw, "interpolation", varies ? "LINEAR" : "STEP");
                jw_kint(&sw, "output", out_acc);
                jw_obj_end(&sw);
                jw_obj_begin(&w);
                jw_kint(&w, "sampler", nsamp++);
                jw_key(&w, "target");
                jw_obj_begin(&w);
                jw_kint(&w, "node", ni);
                jw_kstr(&w, "path", path == 0 ? "translation" : path == 1 ? "rotation" : "scale");
                jw_obj_end(&w);
                jw_obj_end(&w);
            }
        }
        jw_arr_end(&w);
        jw_arr_end(&sw);
        jw_kstr(&w, "name", g->name);
        jw_key(&w, "samplers");
        jw_raw(&w, sw.buf ? sw.buf : "[]");
        jw_obj_end(&w);
        jw_free(&sw);
        free(times);
        free(vals);
        if (nsamp > 0) {
            if (!str_push(&e->animations, &w)) ok = false;
            else e->rep->actions++;
        } else {
            jw_free(&w);
        }
    }
    for (int i = 0; i < e->nen; i++) {
        free(e->en[i].samples);
        e->en[i].samples = NULL;
        free(e->en[i].wsamples);
        e->en[i].wsamples = NULL;
    }
    e->rep->frames = e->frames;
    free(groups);
    return ok;
}

// --- Writing ---------------------------------------------------------------------------------------

static void write_list(JsonWriter* w, const char* key, const StrList* l) {
    if (!l->count) return;
    jw_key(w, key);
    jw_arr_begin(w);
    for (int i = 0; i < l->count; i++) jw_raw(w, l->items[i]);
    jw_arr_end(w);
}

static bool write_document(Exp* e, char* err, size_t err_cap) {
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_key(&w, "asset");
    jw_obj_begin(&w);
    jw_kstr(&w, "generator", "Tlender glTF 2.0 exporter");
    jw_kstr(&w, "version", "2.0");
    jw_obj_end(&w);
    struct { bool on; const char* name; } exts[] = {
        { e->ext_lights, "KHR_lights_punctual" },         { e->ext_transform, "KHR_texture_transform" },
        { e->ext_emissive, "KHR_materials_emissive_strength" }, { e->ext_ior, "KHR_materials_ior" },
        { e->ext_transmission, "KHR_materials_transmission" }, { e->ext_clearcoat, "KHR_materials_clearcoat" },
        { e->ext_sheen, "KHR_materials_sheen" },          { e->ext_specular, "KHR_materials_specular" },
        { e->vrm != NULL, "VRMC_springBone" },
    };
    bool any = false;
    for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++) any |= exts[i].on;
    if (any) {
        jw_key(&w, "extensionsUsed");
        jw_arr_begin(&w);
        for (size_t i = 0; i < sizeof exts / sizeof exts[0]; i++)
            if (exts[i].on) jw_str(&w, exts[i].name);
        jw_arr_end(&w);
    }
    if (e->ext_lights || e->vrm) {
        jw_key(&w, "extensions");
        jw_obj_begin(&w);
        if (e->ext_lights) {
            jw_key(&w, "KHR_lights_punctual");
            jw_obj_begin(&w);
            write_list(&w, "lights", &e->lights);
            jw_obj_end(&w);
        }
        if (e->vrm) {
            jw_key(&w, "VRMC_springBone");
            jw_raw(&w, e->vrm);
        }
        jw_obj_end(&w);
    }
    jw_kint(&w, "scene", 0);
    jw_key(&w, "scenes");
    jw_arr_begin(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "name", "Scene");
    jw_key(&w, "nodes");
    jw_arr_begin(&w);
    for (int i = 0; i < e->nen; i++)
        if (e->en[i].parent < 0) jw_int(&w, i);
    jw_arr_end(&w);
    jw_obj_end(&w);
    jw_arr_end(&w);
    write_list(&w, "nodes", &e->nodes);
    write_list(&w, "animations", &e->animations);
    write_list(&w, "materials", &e->materials);
    write_list(&w, "meshes", &e->meshes);
    write_list(&w, "textures", &e->textures);
    write_list(&w, "images", &e->images);
    write_list(&w, "skins", &e->skins);
    write_list(&w, "cameras", &e->cameras);
    write_list(&w, "samplers", &e->samplers);
    if (e->naccs) {
        jw_key(&w, "accessors");
        jw_arr_begin(&w);
        for (int i = 0; i < e->naccs; i++) {
            const Accessor* a = &e->accs[i];
            jw_obj_begin(&w);
            jw_kint(&w, "bufferView", a->view);
            jw_kint(&w, "componentType", a->ctype);
            jw_kint(&w, "count", a->count);
            if (a->minmax) {
                jw_kfloats(&w, "max", a->max, a->comps);
                jw_kfloats(&w, "min", a->min, a->comps);
            }
            jw_kstr(&w, "type", a->type);
            jw_obj_end(&w);
        }
        jw_arr_end(&w);
        jw_key(&w, "bufferViews");
        jw_arr_begin(&w);
        for (int i = 0; i < e->nviews; i++) {
            const View* v = &e->views[i];
            jw_obj_begin(&w);
            jw_kint(&w, "buffer", 0);
            jw_kint(&w, "byteLength", (long long)v->length);
            jw_kint(&w, "byteOffset", (long long)v->offset);
            if (v->target) jw_kint(&w, "target", v->target);
            jw_obj_end(&w);
        }
        jw_arr_end(&w);
    }
    blob_align(&e->bin, 4);
    char bin_name[300];
    snprintf(bin_name, sizeof bin_name, "%s.bin", e->stem);
    if (e->bin.len) {
        jw_key(&w, "buffers");
        jw_arr_begin(&w);
        jw_obj_begin(&w);
        jw_kint(&w, "byteLength", (long long)e->bin.len);
        if (e->format == FMT_SEPARATE) {
            char uri[900];
            size_t k = 0;
            for (const char* c = bin_name; *c && k + 4 < sizeof uri; c++) {
                if (*c == ' ' || *c == '%' || *c == '#') k += (size_t)snprintf(uri + k, sizeof uri - k, "%%%02X", (unsigned char)*c);
                else uri[k++] = *c;
            }
            uri[k] = '\0';
            jw_kstr(&w, "uri", uri);
        } else if (e->format == FMT_EMBEDDED) {
            char* b64 = gltf_base64_encode(e->bin.data, e->bin.len);
            size_t n = b64 ? strlen(b64) + 64 : 0;
            char* uri = b64 ? malloc(n) : NULL;
            if (uri) snprintf(uri, n, "data:application/octet-stream;base64,%s", b64);
            jw_kstr(&w, "uri", uri ? uri : "");
            free(uri);
            free(b64);
        }
        jw_obj_end(&w);
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    if (w.fail || e->bin.fail) {
        jw_free(&w);
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    bool ok;
    if (e->format == FMT_GLB) {
        size_t jl = (w.len + 3) & ~(size_t)3, bl = e->bin.len;
        size_t total = 12 + 8 + jl + (bl ? 8 + bl : 0);
        uint8_t* glb = malloc(total);
        ok = glb != NULL;
        if (ok) {
            uint32_t hdr[5] = { GLB_MAGIC, 2, (uint32_t)total, (uint32_t)jl, GLB_CHUNK_JSON };
            memcpy(glb, hdr, 20);
            memcpy(glb + 20, w.buf, w.len);
            memset(glb + 20 + w.len, ' ', jl - w.len);
            if (bl) {
                uint32_t bh[2] = { (uint32_t)bl, GLB_CHUNK_BIN };
                memcpy(glb + 20 + jl, bh, 8);
                memcpy(glb + 28 + jl, e->bin.data, bl);
            }
            ok = gltf_write_file(e->path, glb, total, NULL, 0);
            free(glb);
        }
    } else {
        ok = true;
        if (e->format == FMT_SEPARATE && e->bin.len) {
            char bp[1400];
            snprintf(bp, sizeof bp, "%s/%s", e->dir, bin_name);
            ok = gltf_write_file(bp, e->bin.data, e->bin.len, NULL, 0);
        }
        if (ok) ok = gltf_write_file(e->path, w.buf, w.len, NULL, 0);
    }
    jw_free(&w);
    if (!ok && err && err_cap) snprintf(err, err_cap, "%s", TR("Não foi possível gravar o arquivo."));
    return ok;
}

static bool write_nodes(Exp* e) {
    int* first = malloc(sizeof(int) * ((size_t)e->nen + 1));
    int* next = malloc(sizeof(int) * ((size_t)e->nen + 1));
    if (!first || !next) {
        free(first);
        free(next);
        return false;
    }
    for (int i = 0; i < e->nen; i++) first[i] = next[i] = -1;
    for (int i = e->nen - 1; i >= 0; i--) // the children of each node, in node order
        if (e->en[i].parent >= 0) {
            next[i] = first[e->en[i].parent];
            first[e->en[i].parent] = i;
        }
    bool ok = true;
    for (int i = 0; i < e->nen && ok; i++) {
        ENode* n = &e->en[i];
        local_trs(parent_matrix(e, n), n->world, n->t, n->r, n->s);
        JsonWriter w;
        jw_init(&w);
        jw_obj_begin(&w);
        if (n->camera >= 0) jw_kint(&w, "camera", n->camera);
        if (first[i] >= 0) {
            jw_key(&w, "children");
            jw_arr_begin(&w);
            for (int k = first[i]; k >= 0; k = next[k]) jw_int(&w, k);
            jw_arr_end(&w);
        }
        if (n->light >= 0) {
            jw_key(&w, "extensions");
            jw_obj_begin(&w);
            jw_key(&w, "KHR_lights_punctual");
            jw_obj_begin(&w);
            jw_kint(&w, "light", n->light);
            jw_obj_end(&w);
            jw_obj_end(&w);
        }
        if (n->mesh >= 0) jw_kint(&w, "mesh", n->mesh);
        jw_kstr(&w, "name", n->name);
        if (n->skinned) {
            // glTF ignores a skinned mesh node's transform: none is written (Blender), the identity
            n->t[0] = n->t[1] = n->t[2] = 0.0f;
            n->r[0] = n->r[1] = n->r[2] = 0.0f;
            n->r[3] = 1.0f;
            n->s[0] = n->s[1] = n->s[2] = 1.0f;
        } else {
            if (n->r[0] != 0.0f || n->r[1] != 0.0f || n->r[2] != 0.0f || n->r[3] != 1.0f) jw_kfloats(&w, "rotation", n->r, 4);
            if (n->s[0] != 1.0f || n->s[1] != 1.0f || n->s[2] != 1.0f) jw_kfloats(&w, "scale", n->s, 3);
        }
        if (n->skin >= 0) jw_kint(&w, "skin", n->skin);
        if (!n->skinned && (n->t[0] != 0.0f || n->t[1] != 0.0f || n->t[2] != 0.0f)) jw_kfloats(&w, "translation", n->t, 3);
        jw_obj_end(&w);
        ok = str_push(&e->nodes, &w);
    }
    free(first);
    free(next);
    return ok;
}

static void exp_free(Exp* e) {
    StrList* lists[] = { &e->nodes, &e->meshes, &e->materials, &e->textures, &e->samplers, &e->images,
                         &e->skins, &e->animations, &e->cameras, &e->lights };
    for (size_t i = 0; i < sizeof lists / sizeof lists[0]; i++) str_free(lists[i]);
    free(e->bin.data);
    free(e->views);
    free(e->accs);
    for (int i = 0; i < e->nen; i++) free(e->en[i].samples);
    free(e->en);
    free(e->node_of);
    free(e->eff_parent);
    free(e->kid_start);
    free(e->kids);
    if (e->joint_of)
        for (int i = 0; i < e->s->object_count; i++) free(e->joint_of[i]);
    free(e->joint_of);
    free(e->neutral_of);
    free(e->skin_of);
    free(e->exported);
    free(e->mat_of);
    free(e->mkeys);
    free(e->imgs);
    free(e->tex_key);
    free(e->xjoint);
    free(e->vrm);
}

static bool same_ext(const char* a, const char* b) {
    for (; *a && *b; a++, b++)
        if ((*a | 32) != (*b | 32)) return false;
    return *a == *b;
}

bool gltf_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoExportOptions defaults;
    if (!opt) {
        io_format_defaults(&g_io_gltf, NULL, &defaults);
        opt = &defaults;
    }
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    static Exp e; // large; one export at a time (main thread)
    memset(&e, 0, sizeof e);
    e.s = s;
    e.opt = opt;
    e.rep = rep;
    // The variant decides the kind of file; its extension follows (Blender changes it the same way)
    e.format = opt->variant == 1 ? FMT_SEPARATE : opt->variant == 2 ? FMT_EMBEDDED : FMT_GLB;
    snprintf(e.path, sizeof e.path, "%s", path);
    char* dot = strrchr(e.path, '.');
    char* sep = strrchr(e.path, '/');
    char* sep2 = strrchr(e.path, '\\');
    if (sep2 > sep) sep = sep2;
    if (!dot || (sep && dot < sep)) dot = e.path + strlen(e.path);
    const char* want = e.format == FMT_GLB ? ".glb" : ".gltf";
    if (!same_ext(dot, want) && !(e.format == FMT_GLB && same_ext(dot, ".vrm"))) { // a .vrm is a GLB
        bool known = same_ext(dot, ".glb") || same_ext(dot, ".gltf");
        snprintf(known ? dot : e.path + strlen(e.path), sizeof e.path - (size_t)((known ? dot : e.path + strlen(e.path)) - e.path), "%s", want);
    }
    io_dirname(e.path, e.dir, sizeof e.dir);
    const char* b = base_name(e.path);
    snprintf(e.stem, sizeof e.stem, "%s", b);
    char* sd = strrchr(e.stem, '.');
    if (sd) *sd = '\0';
    scene_update_world(s);
    scene_evaluate(s, -1);
    int no = s->object_count;
    e.exported = io_export_object_mask(s, opt);
    e.node_of = malloc(sizeof(int) * ((size_t)no + 1));
    e.joint_of = calloc((size_t)no + 1, sizeof(int*));
    e.neutral_of = malloc(sizeof(int) * ((size_t)no + 1));
    e.skin_of = malloc(sizeof(int) * ((size_t)no + 1));
    e.mat_of = malloc(sizeof(int) * ((size_t)s->material_count + 1));
    bool ok = e.exported && e.node_of && e.joint_of && e.neutral_of && e.skin_of && e.mat_of;
    for (int i = 0; ok && i < no; i++) e.node_of[i] = e.neutral_of[i] = e.skin_of[i] = -1;
    for (int i = 0; ok && i < s->material_count; i++) e.mat_of[i] = -2;
    // Nodes: roots (no exported ancestor) and their children
    if (ok) ok = object_children(&e);
    for (int i = 0; ok && i < no; i++)
        if (e.exported[i] && e.node_of[i] < 0 && e.eff_parent[i] < 0) ok = add_object_nodes(&e, i);
    // Data
    for (int i = 0; ok && i < e.nen; i++) {
        ENode* n = &e.en[i];
        if (n->object < 0) continue;
        Object* o = &s->objects[n->object];
        rep->objects++;
        if (object_has_mesh(o)) {
            int ao = o->deform_armature;
            bool skinned = !opt->apply_deform && opt->armatures && o->deform_modifier && ao >= 0 && ao < no && e.exported[ao] &&
                           e.joint_of[ao] && s->meshes[o->mesh].vgroup_count > 0;
            SkinInfo si;
            memset(&si, 0, sizeof si);
            if (skinned) {
                const Mesh* m = &s->meshes[o->mesh];
                const Armature* a = object_armature_c(s, &s->objects[ao]);
                si.group_joint = malloc(sizeof(int) * (size_t)m->vgroup_count);
                if (!si.group_joint) ok = false;
                for (int g = 0; ok && g < m->vgroup_count; g++) si.group_joint[g] = armature_find_bone(a, m->vgroups[g].name);
                si.neutral = a->bone_count;
            }
            if (ok) n->mesh = export_mesh(&e, n->object, skinned, &si);
            n = &e.en[i];
            if (n->mesh >= 0) n->morphs = mesh_morphs(&e, &s->objects[n->object]);
            if (skinned && n->mesh >= 0) {
                n->skinned = true;
                if (si.need_neutral && e.neutral_of[ao] < 0) {
                    int nn = new_enode(&e);
                    if (nn < 0) ok = false;
                    else {
                        ENode* nb = &e.en[nn];
                        nb->arm_object = ao;
                        nb->parent = e.node_of[ao];
                        snprintf(nb->name, sizeof nb->name, "neutral_bone");
                        nb->world = nb->bind = mat4_mul(object_matrix(&s->objects[ao]), axis_correction());
                        e.neutral_of[ao] = nn;
                    }
                }
                e.skin_of[ao] = -3;
                n = &e.en[i];
                n->skin = ao; // resolved after the skins are written
            }
            free(si.group_joint);
        } else if (o->type == OBJ_CAMERA && opt->cameras) {
            n->camera = export_camera(&e, o);
        } else if (o->type == OBJ_LIGHT && opt->lights) {
            n->light = export_light(&e, o);
        } else if (o->type == OBJ_ARMATURE) {
            rep->armatures++;
            // Blender writes a skin for every armature, even one no mesh uses (its joints stay bones on import)
            if (opt->armatures && e.joint_of[n->object] && e.skin_of[n->object] == -1) e.skin_of[n->object] = -3;
        }
    }
    if (ok && opt->armatures) ok = export_vrm(&e);
    if (ok) ok = write_skins(&e);
    for (int i = 0; ok && i < e.nen; i++)
        if (e.en[i].skin >= 0) e.en[i].skin = e.skin_of[e.en[i].skin];
    if (ok) ok = write_nodes(&e);
    if (ok && opt->animation) ok = export_animations(&e);
    if (ok) ok = write_document(&e, err, err_cap);
    else if (err && err_cap && !err[0]) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    if (ok) {
        if (strcmp(e.path, path) != 0) io_report_warn(rep, TR("Gravado como %s"), e.path);
        if (e.area_lights) io_report_warn(rep, TR("%d luzes de área ficaram de fora (o glTF não tem)"), e.area_lights);
        if (e.approx_materials) io_report_warn(rep, TR("%d materiais aproximados (nodes que o glTF não descreve)"), e.approx_materials);
        if (e.bad_images) io_report_warn(rep, TR("%d imagens não puderam ser gravadas (só PNG e JPEG)"), e.bad_images);
        if (e.clip_textures) io_report_warn(rep, TR("%d texturas com extensão Clip viraram Extend"), e.clip_textures);
        if (e.no_bake_layers) io_report_warn(rep, TR("Sem bake: camadas e AnimGraph ficaram de fora"));
        if (e.vrm) io_report_warn(rep, TR("Simulação dos ossos gravada como spring bones do VRM (VRMC_springBone)"));
        if (e.vrm_jiggle) io_report_warn(rep, TR("%d ossos com mola (jiggle) gravados como cadeias (o VRM não tem a mola da cabeça)"), e.vrm_jiggle);
        int bbones = 0;
        for (int i = 0; i < no; i++) {
            const Armature* a = e.exported[i] && s->objects[i].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[i]) : NULL;
            bool any = false;
            for (int b = 0; a && b < a->bone_count; b++) any |= a->bones[b].bbone_segments > 1;
            bbones += any;
        }
        if (bbones) io_report_warn(rep, TR("%d armatures com B-Bones exportadas como ossos comuns (o glTF não tem B-Bones)"), bbones);
    }
    exp_free(&e);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

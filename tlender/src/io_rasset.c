// Export to the Rivora Engine (.rasset version 1, io_rasset.h; plan item A9). What goes in: the objects the options
// select as nodes (local TRS to the nearest written ancestor), mesh objects as triangles split by material with
// normals and UVs (the corners split where those differ), the skin of meshes deformed by a written armature (up to 4
// weights per vertex, normalized, deform bones only), the armatures as skeletons with their rest pose, the materials
// as metallic-roughness PBR with the images' bytes, lights and cameras, and the animation sampled on every frame step
// (every node and bone; a track that never changes keeps one sample). Shape keys, B-Bone shapes and the other
// modifiers' data are not in version 1 (reported). A mesh with no Armature modifier parented to a bone (Parent > Bone,
// itself or through plain objects it hangs from: a robot's pieces, the Rivora Engine's report #164) goes out skinned to
// that bone with weight 1, its bind the place it has with the bone at rest: a reader gets a rigid rig as a skin. Meshes
// off in render and the bones' custom shapes (a rig's widgets) stay out. The scene is left as it was.
#include "io_rasset.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "anim_trail.h"
#include "armature.h"
#include "camera.h"
#include "i18n.h"
#include "platform.h"
#include "rig.h"
#include "shapekey.h"

_Static_assert(sizeof(RAssetHeader) == 64, "RAssetHeader");
_Static_assert(sizeof(RChunk) == 24, "RChunk");
_Static_assert(sizeof(RNode) == 64, "RNode");
_Static_assert(sizeof(RMesh) == 176, "RMesh");
_Static_assert(sizeof(RMaterial) == 120, "RMaterial");
_Static_assert(sizeof(RTexture) == 64, "RTexture");
_Static_assert(sizeof(RBone) == 120, "RBone");
_Static_assert(sizeof(RLight) == 56, "RLight");
_Static_assert(sizeof(RCamera) == 64, "RCamera");
_Static_assert(sizeof(RTrack) == 24, "RTrack");
_Static_assert(sizeof(RAnim) == 32, "RAnim");

// --- Growing buffers ------------------------------------------------------------------------------------------------
typedef struct Buf {
    uint8_t* data;
    size_t len, cap;
    bool fail;
} Buf;

static size_t buf_put(Buf* b, const void* p, size_t n) {
    size_t at = b->len;
    if (b->fail) return at;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 4096;
        while (cap < b->len + n) cap *= 2;
        uint8_t* d = realloc(b->data, cap);
        if (!d) {
            b->fail = true;
            return at;
        }
        b->data = d;
        b->cap = cap;
    }
    if (p) memcpy(b->data + b->len, p, n);
    else memset(b->data + b->len, 0, n);
    b->len += n;
    return at;
}

static void buf_align(Buf* b) {
    static const uint8_t zero[16] = { 0 };
    if (b->len & 15) buf_put(b, zero, 16 - (b->len & 15));
}

// --- The export -----------------------------------------------------------------------------------------------------
typedef struct ImageBytes {
    char path[TL_IMAGE_PATH_LEN];
    size_t blob, size; // offset in the blob (relative), bytes (0: unreadable)
    char ext[8];
} ImageBytes;

typedef struct Rx {
    Scene* s;
    const IoExportOptions* opt;
    IoReport* rep;
    bool* exported;
    int* node_of;       // object -> node (-1)
    int* skel_of;       // armature object -> skeleton (-1)
    int* mat_of;        // material -> RMaterial (-2 not yet, -1 none)
    Buf strs, blob;     // blob offsets are relative until the file is laid out
    Buf nodes, meshes, mats, texs, skels, lights, cams, anims;
    int* node_obj;      // node -> object
    int nnodes;
    ImageBytes* imgs;
    int nimgs, capimgs;
    // relocations: positions (in a record buffer) of u64 fields holding relative blob offsets (+1, 0 = none)
    struct Reloc { Buf* buf; size_t at; }* relocs;
    int nrelocs, caprelocs;
    bool* node_sheared; // per node: some frame had a local matrix with shear
    int shape_keys, bbones, approx, missing_images, sheared_bones;
    // the morph targets (MRPH) and where each one's weight comes from (an object's mesh key), for the MWGT tracks
    Buf morphs, mtracks;
    struct MorphSrc { int obj, key; }* msrc;
    int nmorphs, capmorphs;
} Rx;

static uint32_t str_add(Rx* x, const char* s) {
    if (!s || !s[0]) return 0;
    return (uint32_t)buf_put(&x->strs, s, strlen(s) + 1);
}

// Data into the blob (16-byte aligned); returns the relative offset + 1 (0: nothing).
static uint64_t blob_add(Rx* x, const void* p, size_t n) {
    if (!n) return 0;
    buf_align(&x->blob);
    return (uint64_t)buf_put(&x->blob, p, n) + 1;
}

static void reloc(Rx* x, Buf* b, size_t record_at, size_t field_off) {
    if (x->nrelocs == x->caprelocs) {
        int cap = x->caprelocs ? x->caprelocs * 2 : 64;
        struct Reloc* r = realloc(x->relocs, sizeof *r * (size_t)cap);
        if (!r) {
            b->fail = true;
            return;
        }
        x->relocs = r;
        x->caprelocs = cap;
    }
    x->relocs[x->nrelocs].buf = b;
    x->relocs[x->nrelocs++].at = record_at + field_off;
}

static void trs_of(mat4 m, float t[3], float r[4], float s[3]) {
    vec3 loc, sc;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &sc);
    float q[4];
    quat_from_mat4(rot, q);
    t[0] = loc.x, t[1] = loc.y, t[2] = loc.z;
    r[0] = q[1], r[1] = q[2], r[2] = q[3], r[3] = q[0];
    s[0] = sc.x, s[1] = sc.y, s[2] = sc.z;
}

// A matrix the TRS cannot hold (shear: a non-uniformly scaled parent turned under it)
static bool sheared(mat4 m) {
    float t[3], r[4], s[3], back[16];
    trs_of(m, t, r, s);
    rasset_trs_matrix(t, r, s, back);
    float d = 0.0f, size = 1.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(back[i] - m.m[i])), size = fmaxf(size, fabsf(m.m[i]));
    return d > 1e-4f * size;
}

static mat4 local_of(mat4 parent, mat4 world) {
    mat4 inv;
    if (!mat4_inverse(parent, &inv)) inv = mat4_identity();
    return mat4_mul(inv, world);
}

// The nearest written ancestor of an object (-1).
static int written_parent(const Rx* x, int oi) {
    const Scene* s = x->s;
    int p = s->objects[oi].parent;
    for (int guard = 0; p >= 0 && p < s->object_count && guard < s->object_count; guard++) {
        if (x->exported[p]) return p;
        p = s->objects[p].parent;
    }
    return -1;
}

static bool add_node(Rx* x, int oi) {
    if (x->node_of[oi] >= 0) return true;
    int p = written_parent(x, oi);
    if (p >= 0 && !add_node(x, p)) return false;
    RNode n;
    memset(&n, 0, sizeof n);
    const Object* o = &x->s->objects[oi];
    n.name = str_add(x, o->name);
    n.parent = p >= 0 ? x->node_of[p] : -1;
    n.ref = -1;
    mat4 w = object_matrix(o);
    trs_of(p >= 0 ? local_of(object_matrix(&x->s->objects[p]), w) : w, n.t, n.r, n.s);
    n.flags = o->hide ? 1u : 0u;
    buf_put(&x->nodes, &n, sizeof n);
    int* no = realloc(x->node_obj, sizeof(int) * (size_t)(x->nnodes + 1));
    if (!no) return false;
    x->node_obj = no;
    x->node_obj[x->nnodes] = oi;
    x->node_of[oi] = x->nnodes++;
    return !x->nodes.fail;
}

static RNode* node_at(Rx* x, int i) { return (RNode*)x->nodes.data + i; }

// The bone a mesh rides whole (no Armature modifier): parented to a bone of a written armature, itself or through the
// plain objects it hangs from -> the bone and *arm (the armature object); -1: none
static int rigid_bone_of(const Rx* x, int oi, int* arm) {
    const Scene* s = x->s;
    for (int guard = 0, i = oi; guard < s->object_count && i >= 0 && i < s->object_count; guard++) {
        const Object* o = &s->objects[i];
        int p = o->parent;
        if (p < 0 || p >= s->object_count || p == i) return -1;
        const Object* po = &s->objects[p];
        if (po->type == OBJ_ARMATURE) {
            if (o->parent_type != PARENT_BONE || !x->exported[p] || x->skel_of[p] < 0) return -1;
            const Armature* a = object_armature_c(s, po);
            int b = a ? armature_find_bone(a, o->parent_bone) : -1;
            if (b >= 0) *arm = p;
            return b;
        }
        i = p;
    }
    return -1;
}

// --- Materials and textures ---------------------------------------------------------------------------------------------
static uint8_t* read_whole(const char* path, size_t* len) {
    *len = 0;
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t* d = n > 0 ? malloc((size_t)n) : NULL;
    if (d && fread(d, 1, (size_t)n, f) != (size_t)n) {
        free(d);
        d = NULL;
    }
    fclose(f);
    if (d) *len = (size_t)n;
    return d;
}

static const ImageBytes* image_bytes(Rx* x, const char* path) {
    for (int i = 0; i < x->nimgs; i++)
        if (strcmp(x->imgs[i].path, path) == 0) return &x->imgs[i];
    if (x->nimgs == x->capimgs) {
        int cap = x->capimgs ? x->capimgs * 2 : 8;
        ImageBytes* n = realloc(x->imgs, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        x->imgs = n;
        x->capimgs = cap;
    }
    ImageBytes* ib = &x->imgs[x->nimgs++];
    memset(ib, 0, sizeof *ib);
    snprintf(ib->path, sizeof ib->path, "%s", path);
    size_t len;
    uint8_t* d = read_whole(path, &len);
    if (d) {
        ib->blob = (size_t)blob_add(x, d, len);
        ib->size = len;
        const char* e = io_image_ext_of(d, len);
        if (e) snprintf(ib->ext, sizeof ib->ext, "%s", e);
        free(d);
    } else {
        x->missing_images++;
    }
    x->rep->images += d != NULL;
    return ib;
}

static int add_texture(Rx* x, const IoTexture* t) {
    if (!t->path[0]) return -1;
    const ImageBytes* ib = image_bytes(x, t->path);
    if (!ib) return -1;
    RTexture r;
    memset(&r, 0, sizeof r);
    const char* base = t->path;
    for (const char* c = t->path; *c; c++)
        if (*c == '/' || *c == '\\') base = c + 1;
    r.name = str_add(x, base);
    r.path = str_add(x, t->path);
    r.ext = str_add(x, ib->ext);
    r.channel = t->channel;
    r.flags = (t->non_color ? RTEX_NON_COLOR : 0) | (t->closest ? RTEX_CLOSEST : 0);
    r.extension = (uint32_t)t->extension;
    memcpy(r.offset, t->offset, sizeof r.offset);
    memcpy(r.scale, t->scale, sizeof r.scale);
    r.rotation = t->rotation;
    r.data = ib->size ? ib->blob : 0;
    r.size = ib->size;
    int index = (int)(x->texs.len / sizeof r);
    size_t at = buf_put(&x->texs, &r, sizeof r);
    if (r.data) reloc(x, &x->texs, at, offsetof(RTexture, data));
    return index;
}

static int add_material(Rx* x, int mi) {
    if (mi < 0 || mi >= x->s->material_count) return -1;
    if (x->mat_of[mi] != -2) return x->mat_of[mi];
    IoPbr p;
    io_pbr_from_material(&x->s->materials[mi], &p);
    RMaterial r;
    memset(&r, 0, sizeof r);
    r.name = str_add(x, x->s->materials[mi].name);
    r.flags = (p.alpha_blend ? RMAT_ALPHA_BLEND : 0) | (p.double_sided ? RMAT_DOUBLE_SIDED : 0) | (p.approximated ? RMAT_APPROXIMATED : 0);
    memcpy(r.base_color, p.base_color, sizeof r.base_color);
    r.base_color[3] = p.alpha;
    r.metallic = p.metallic, r.roughness = p.roughness, r.ior = p.ior, r.alpha_cutoff = p.alpha_cutoff;
    memcpy(r.emission, p.emission_color, sizeof r.emission);
    r.emission_strength = p.emission_strength;
    r.normal_strength = p.normal_strength, r.transmission = p.transmission, r.coat = p.coat, r.coat_roughness = p.coat_roughness;
    r.specular_ior_level = p.specular_ior_level, r.sheen = p.sheen, r.sheen_roughness = p.sheen_roughness, r.subsurface = p.subsurface;
    const IoTexture* tex[RTEX_COUNT] = { &p.base_color_tex, &p.metallic_tex, &p.roughness_tex, &p.normal_tex,
                                         &p.emission_tex, &p.alpha_tex, &p.transmission_tex };
    for (int k = 0; k < RTEX_COUNT; k++) r.tex[k] = x->opt->materials ? add_texture(x, tex[k]) : -1;
    x->approx += p.approximated;
    int index = (int)(x->mats.len / sizeof r);
    buf_put(&x->mats, &r, sizeof r);
    x->mat_of[mi] = index;
    x->rep->materials++;
    return index;
}

// --- Meshes ----------------------------------------------------------------------------------------------------------------
typedef struct VKey {
    uint32_t vert;
    float n[3], uv[2];
} VKey;

static uint32_t hash_key(const VKey* k) {
    const uint8_t* p = (const uint8_t*)k;
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < sizeof *k; i++) h = (h ^ p[i]) * 16777619u;
    return h;
}

// The 4 largest weights of the deform bones (normalized); all 0 when none.
static void vertex_skin(const Mesh* m, const int* group_bone, uint32_t v, uint16_t jj[4], float ww[4]) {
    int cnt = 0;
    int j[4] = { 0 };
    float w[4] = { 0 };
    for (int g = 0; g < m->vgroup_count; g++) {
        float wt = m->vgroups[g].w ? m->vgroups[g].w[v] : 0.0f;
        if (wt <= 0.0f || group_bone[g] < 0) continue;
        int ins = cnt < 4 ? cnt++ : 4;
        if (ins == 4) {
            if (wt <= w[3]) continue;
            ins = 3;
        }
        while (ins > 0 && w[ins - 1] < wt) {
            w[ins] = w[ins - 1];
            j[ins] = j[ins - 1];
            ins--;
        }
        w[ins] = wt;
        j[ins] = group_bone[g];
    }
    float sum = w[0] + w[1] + w[2] + w[3];
    for (int k = 0; k < 4; k++) {
        jj[k] = (uint16_t)(sum > 0.0f ? j[k] : 0);
        ww[k] = sum > 0.0f ? w[k] / sum : 0.0f;
    }
}

// rigid_bone >= 0: every vertex follows that bone whole (a piece parented to it), else the vertex groups' deform bones
static int add_mesh(Rx* x, int oi, int skel, const Armature* a, mat4 bind, int rigid_bone) {
    Scene* s = x->s;
    Object* o = &s->objects[oi];
    const Mesh* m = io_export_mesh(s, o, x->opt);
    if (!m || !m->face_count) return -1;
    const Mesh* base = &s->meshes[o->mesh];
    // shape keys go as morph targets when the exported mesh has the base's vertices (no modifier changed them)
    bool morphs = base->sk && base->sk->count > 1 && m->vert_count == base->vert_count;
    if (base->sk && base->sk->count > 1 && !morphs) x->shape_keys++;
    int* group_bone = NULL;
    if (skel >= 0 && rigid_bone < 0) {
        group_bone = malloc(sizeof(int) * (size_t)(m->vgroup_count + 1));
        if (!group_bone) return -1;
        for (int g = 0; g < m->vgroup_count; g++) {
            int b = armature_find_bone(a, m->vgroups[g].name);
            group_bone[g] = b >= 0 && a->bones[b].deform ? b : -1;
        }
    }
    uint32_t ntri = 0;
    for (uint32_t f = 0; f < m->face_count; f++) ntri += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    size_t nc = (size_t)ntri * 3 + 1;
    vec3* vn = mesh_smooth_face_count(m) ? malloc(sizeof *vn * ((size_t)m->loop_count + 1)) : NULL;
    if (vn) mesh_corner_normals(m, vn);
    uint32_t hcap = 16;
    while (hcap < nc * 2) hcap <<= 1;
    uint32_t* table = malloc(sizeof(uint32_t) * hcap);
    VKey* keys = malloc(sizeof(VKey) * nc);
    uint32_t* idx = malloc(sizeof(uint32_t) * nc);
    float* pos = malloc(sizeof(float) * 3 * nc);
    float* nrm = malloc(sizeof(float) * 3 * nc);
    float* uvs = malloc(sizeof(float) * 2 * nc);
    uint32_t* src = malloc(sizeof(uint32_t) * nc);
    uint16_t* jnt = skel >= 0 ? malloc(sizeof(uint16_t) * 4 * nc) : NULL;
    float* wts = skel >= 0 ? malloc(sizeof(float) * 4 * nc) : NULL;
    RSubmesh subs[TL_MAX_SLOTS + 1];
    int nsubs = 0;
    bool ok = table && keys && idx && pos && nrm && uvs && src && (skel < 0 || (jnt && wts));
    bool use_uv = x->opt->uvs && mesh_has_uv(m);
    uint32_t nv = 0, ni = 0;
    float bmin[3] = { 0, 0, 0 }, bmax[3] = { 0, 0, 0 };
    if (ok)
        for (uint32_t i = 0; i < hcap; i++) table[i] = UINT32_MAX;
    // One submesh per used slot, in slot order
    int nslots = o->slot_count > 0 ? o->slot_count : 1;
    for (int slot = 0; ok && slot < nslots && slot <= TL_MAX_SLOTS; slot++) {
        uint32_t first = ni;
        for (uint32_t f = 0; f < m->face_count; f++) {
            int fs = m->face_mat ? m->face_mat[f] : 0;
            if (fs >= nslots) fs = nslots - 1;
            if (fs != slot) continue;
            uint32_t st = m->face_start[f], c = m->face_size[f];
            if (c < 3) continue;
            vec3 fn = mesh_face_normal(m, f);
            for (uint32_t t = 1; t + 1 < c; t++) {
                uint32_t corners[3] = { st, st + t, st + t + 1 };
                for (int k = 0; k < 3; k++) {
                    uint32_t l = corners[k], v = m->loops[l];
                    VKey key;
                    memset(&key, 0, sizeof key);
                    key.vert = v;
                    vec3 n = vn && mesh_face_smooth(m, f) ? vn[l] : fn;
                    if (v3_dot(n, n) < 1e-12f) n = v3(0, 0, 1);
                    key.n[0] = n.x, key.n[1] = n.y, key.n[2] = n.z;
                    if (use_uv) key.uv[0] = m->uv[l][0], key.uv[1] = m->uv[l][1];
                    uint32_t h = hash_key(&key) & (hcap - 1), at;
                    for (;;) {
                        uint32_t q = table[h];
                        if (q == UINT32_MAX) {
                            at = nv++;
                            table[h] = at;
                            keys[at] = key;
                            vec3 p = m->co[v];
                            pos[3 * at] = p.x, pos[3 * at + 1] = p.y, pos[3 * at + 2] = p.z;
                            memcpy(nrm + 3 * at, key.n, sizeof key.n);
                            memcpy(uvs + 2 * at, key.uv, sizeof key.uv);
                            src[at] = v;
                            if (skel >= 0 && rigid_bone >= 0) {
                                uint16_t* jj = jnt + 4 * at;
                                float* ww = wts + 4 * at;
                                jj[0] = (uint16_t)rigid_bone, jj[1] = jj[2] = jj[3] = 0;
                                ww[0] = 1.0f, ww[1] = ww[2] = ww[3] = 0.0f;
                            } else if (skel >= 0)
                                vertex_skin(m, group_bone, v, jnt + 4 * at, wts + 4 * at);
                            float pp[3] = { p.x, p.y, p.z };
                            for (int c3 = 0; c3 < 3; c3++) {
                                if (at == 0 || pp[c3] < bmin[c3]) bmin[c3] = pp[c3];
                                if (at == 0 || pp[c3] > bmax[c3]) bmax[c3] = pp[c3];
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
        if (ni > first) {
            RSubmesh* sm = &subs[nsubs++];
            memset(sm, 0, sizeof *sm);
            sm->first_index = first;
            sm->index_count = ni - first;
            sm->material = o->slot_count > 0 && x->opt->materials ? add_material(x, object_material(o, slot)) : -1;
        }
    }
    int index = -1;
    if (ok && ni) {
        RMesh r;
        memset(&r, 0, sizeof r);
        r.name = str_add(x, o->name);
        r.vertex_count = nv;
        r.index_count = ni;
        r.submesh_count = (uint32_t)nsubs;
        r.skeleton = skel;
        r.flags = (x->opt->normals ? RMESH_NORMALS : 0) | (use_uv ? RMESH_UVS : 0) | (skel >= 0 ? RMESH_SKIN : 0);
        r.positions = blob_add(x, pos, sizeof(float) * 3 * nv);
        r.normals = x->opt->normals ? blob_add(x, nrm, sizeof(float) * 3 * nv) : 0;
        r.uvs = use_uv ? blob_add(x, uvs, sizeof(float) * 2 * nv) : 0;
        r.joints = skel >= 0 ? blob_add(x, jnt, sizeof(uint16_t) * 4 * nv) : 0;
        r.weights = skel >= 0 ? blob_add(x, wts, sizeof(float) * 4 * nv) : 0;
        r.indices = blob_add(x, idx, sizeof(uint32_t) * ni);
        r.submeshes = blob_add(x, subs, sizeof(RSubmesh) * (size_t)nsubs);
        r.source = blob_add(x, src, sizeof(uint32_t) * nv);
        memcpy(r.bind, bind.m, sizeof r.bind);
        memcpy(r.bounds_min, bmin, sizeof bmin);
        memcpy(r.bounds_max, bmax, sizeof bmax);
        index = (int)(x->meshes.len / sizeof r);
        size_t at = buf_put(&x->meshes, &r, sizeof r);
        static const size_t fields[] = { offsetof(RMesh, positions), offsetof(RMesh, normals), offsetof(RMesh, uvs),
                                         offsetof(RMesh, joints),    offsetof(RMesh, weights), offsetof(RMesh, indices),
                                         offsetof(RMesh, submeshes), offsetof(RMesh, source) };
        for (size_t k = 0; k < sizeof fields / sizeof fields[0]; k++) {
            uint64_t v;
            memcpy(&v, (const uint8_t*)&r + fields[k], sizeof v);
            if (v) reloc(x, &x->meshes, at, fields[k]);
        }
        x->rep->meshes++;
        x->rep->vertices += (int)nv;
        x->rep->faces += (int)(ni / 3);
        // the morph targets: each key's offsets on the exported vertices (by the vertex each one came from)
        vec3* dense = morphs ? malloc(sizeof(vec3) * ((size_t)base->vert_count + 1)) : NULL;
        float* deltas = morphs ? malloc(sizeof(float) * 3 * (size_t)nv + 4) : NULL;
        for (int k = 1; dense && deltas && k < base->sk->count; k++) {
            const ShapeKey* key = &base->sk->keys[k];
            memset(dense, 0, sizeof(vec3) * (size_t)base->vert_count);
            for (uint32_t q = 0; q < key->n; q++)
                if (key->vi[q] < base->vert_count) dense[key->vi[q]] = key->d[q];
            for (uint32_t v = 0; v < nv; v++) {
                vec3 d = src[v] < base->vert_count ? dense[src[v]] : v3(0, 0, 0);
                deltas[3 * v] = d.x, deltas[3 * v + 1] = d.y, deltas[3 * v + 2] = d.z;
            }
            if (x->nmorphs == x->capmorphs) {
                int cap = x->capmorphs ? x->capmorphs * 2 : 64;
                struct MorphSrc* ms = realloc(x->msrc, sizeof *ms * (size_t)cap);
                if (!ms) break;
                x->msrc = ms, x->capmorphs = cap;
            }
            RMorph rm;
            memset(&rm, 0, sizeof rm);
            rm.name = str_add(x, key->name);
            rm.mesh = (uint32_t)index;
            rm.deltas = blob_add(x, deltas, sizeof(float) * 3 * nv);
            rm.weight = key->mute ? 0.0f : key->value;
            rm.range_min = key->slider_min, rm.range_max = key->slider_max;
            size_t mat = buf_put(&x->morphs, &rm, sizeof rm);
            if (rm.deltas) reloc(x, &x->morphs, mat, offsetof(RMorph, deltas));
            x->msrc[x->nmorphs].obj = oi, x->msrc[x->nmorphs].key = k;
            x->nmorphs++;
            x->rep->shape_keys++;
        }
        free(dense);
        free(deltas);
    }
    free(group_bone);
    free(vn);
    free(table);
    free(keys);
    free(idx);
    free(pos);
    free(nrm);
    free(uvs);
    free(src);
    free(jnt);
    free(wts);
    return index;
}

// --- Skeletons, lights, cameras -------------------------------------------------------------------------------------------
static int add_skeleton(Rx* x, int oi) {
    if (x->skel_of[oi] >= 0) return x->skel_of[oi];
    const Object* o = &x->s->objects[oi];
    const Armature* a = object_armature_c(x->s, o);
    if (!a) return -1;
    RBone* bones = calloc((size_t)a->bone_count + 1, sizeof *bones);
    if (!bones) return -1;
    bool bb = false;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bn = &a->bones[b];
        RBone* r = &bones[b];
        r->name = str_add(x, bn->name);
        r->parent = bn->parent;
        mat4 rest = bn->rest;
        trs_of(bn->parent >= 0 ? local_of(a->bones[bn->parent].rest, rest) : rest, r->t, r->r, r->s);
        mat4 inv;
        if (!mat4_inverse(rest, &inv)) inv = mat4_identity();
        memcpy(r->inv_bind, inv.m, sizeof r->inv_bind);
        r->length = bn->length;
        r->flags = bn->deform ? RBONE_DEFORM : 0;
        bb |= bn->bbone_segments > 1;
    }
    x->bbones += bb;
    RSkeleton k;
    memset(&k, 0, sizeof k);
    k.name = str_add(x, o->name);
    k.bone_count = (uint32_t)a->bone_count;
    k.bones = blob_add(x, bones, sizeof(RBone) * (size_t)a->bone_count);
    free(bones);
    int index = (int)(x->skels.len / sizeof k);
    size_t at = buf_put(&x->skels, &k, sizeof k);
    if (k.bones) reloc(x, &x->skels, at, offsetof(RSkeleton, bones));
    x->skel_of[oi] = index;
    x->rep->armatures++;
    x->rep->bones += a->bone_count;
    return index;
}

static int add_light(Rx* x, const Object* o) {
    RLight r;
    memset(&r, 0, sizeof r);
    r.name = str_add(x, o->name);
    r.type = o->light_type == LIGHT_SUN ? RLIGHT_SUN : o->light_type == LIGHT_SPOT ? RLIGHT_SPOT : o->light_type == LIGHT_AREA ? RLIGHT_AREA : RLIGHT_POINT;
    memcpy(r.color, o->light_color, sizeof r.color);
    r.power = o->light_power_w;
    r.radius = o->light_radius;
    r.spot_size = o->light_spot_size;
    r.spot_blend = o->light_spot_blend;
    r.area_shape = (uint32_t)o->light_shape;
    r.size_x = o->light_size;
    r.size_y = o->light_size_y;
    int index = (int)(x->lights.len / sizeof r);
    buf_put(&x->lights, &r, sizeof r);
    x->rep->lights++;
    return index;
}

static int add_camera(Rx* x, const Object* o) {
    const RenderSettings* rs = &x->s->render;
    int w = rs->res_x > 0 ? rs->res_x : 1920, h = rs->res_y > 0 ? rs->res_y : 1080;
    const CameraSettings* cs = &o->cam;
    CameraView cv;
    camera_view_params(cs, o->cam_lens_mm, w, h, &cv);
    RCamera r;
    memset(&r, 0, sizeof r);
    r.name = str_add(x, o->name);
    r.type = cs->type == CAM_ORTHO ? RCAM_ORTHOGRAPHIC : cs->type == CAM_PANO ? RCAM_PANORAMIC : RCAM_PERSPECTIVE;
    r.lens_mm = o->cam_lens_mm;
    r.sensor_w = cs->sensor_w;
    r.sensor_h = cs->sensor_h;
    r.yfov = (float)(2.0 * atan(cv.half_h));
    r.aspect = (float)w / (float)h;
    r.ortho_half_w = cv.half_w;
    r.ortho_half_h = cv.half_h;
    r.clip_start = cs->clip_start;
    r.clip_end = cs->clip_end;
    r.shift_x = cs->shift_x;
    r.shift_y = cs->shift_y;
    r.focus_distance = cs->focus_distance;
    r.fstop = cs->use_dof ? cs->fstop : 0.0f;
    int index = (int)(x->cams.len / sizeof r);
    buf_put(&x->cams, &r, sizeof r);
    x->rep->cameras++;
    return index;
}

// --- Animation ------------------------------------------------------------------------------------------------------------
// The local TRS of a node / a bone now (the scene evaluated).
static void sample_node(Rx* x, int ni, float out[10]) {
    int oi = x->node_obj[ni];
    const RNode* n = node_at(x, ni);
    mat4 w = object_matrix(&x->s->objects[oi]);
    mat4 l = n->parent >= 0 ? local_of(object_matrix(&x->s->objects[x->node_obj[n->parent]]), w) : w;
    if (!x->node_sheared[ni] && sheared(l)) x->node_sheared[ni] = true;
    trs_of(l, out, out + 3, out + 7);
}

static void sample_bone(const Armature* a, int b, float out[10], bool* shear) {
    const Bone* bn = &a->bones[b];
    mat4 l = bn->parent >= 0 ? local_of(a->bones[bn->parent].pose, bn->pose) : bn->pose;
    if (!*shear && sheared(l)) *shear = true;
    trs_of(l, out, out + 3, out + 7);
}

typedef struct TrackSrc {
    int node, arm_object, bone; // bone -1: the node itself
    float* samples;
    bool sheared;
} TrackSrc;

static bool add_animation(Rx* x) {
    Scene* s = x->s;
    int fs, fe, step;
    io_export_frames(s, x->opt, &fs, &fe, &step);
    if (fe < fs) return true;
    int nf = (fe - fs) / step + 1;
    if (nf > 100000) nf = 100000;
    // The tracks: every node, every bone of every written skeleton
    int nt = x->nnodes;
    for (int i = 0; i < x->nnodes; i++) {
        const RNode* n = node_at(x, i);
        if (n->kind == RNODE_SKELETON) nt += (int)((const RSkeleton*)x->skels.data)[n->ref].bone_count;
    }
    TrackSrc* tr = calloc((size_t)nt + 1, sizeof *tr);
    x->node_sheared = calloc((size_t)x->nnodes + 1, sizeof(bool));
    if (!tr || !x->node_sheared) {
        free(tr);
        return false;
    }
    int k = 0;
    for (int i = 0; i < x->nnodes; i++) {
        tr[k].node = i, tr[k].bone = -1, tr[k].arm_object = -1;
        k++;
        const RNode* n = node_at(x, i);
        if (n->kind != RNODE_SKELETON) continue;
        int bc = (int)((const RSkeleton*)x->skels.data)[n->ref].bone_count;
        for (int b = 0; b < bc; b++, k++) tr[k].node = i, tr[k].bone = b, tr[k].arm_object = x->node_obj[i];
    }
    bool ok = true;
    for (int t = 0; ok && t < nt; t++) ok = (tr[t].samples = malloc(sizeof(float) * 10 * (size_t)nf)) != NULL;
    float* mw = x->nmorphs ? malloc(sizeof(float) * (size_t)x->nmorphs * (size_t)nf) : NULL; // the morphs' weights
    ok = ok && (!x->nmorphs || mw);
    // Save what the evaluation overwrites (transforms, bone channels, rig properties, shape key values)
    AnimStateSave st;
    memset(&st, 0, sizeof st);
    bool saved = ok && anim_state_save(s, &st);
    float* props = malloc(sizeof(float) * ((size_t)s->rig.prop_count + 1));
    float** sk = calloc((size_t)s->mesh_cap + 1, sizeof *sk);
    ok = ok && saved && props && sk;
    if (ok) {
        for (int p = 0; p < s->rig.prop_count; p++) props[p] = s->rig.props[p].value;
        for (int mi = 0; mi < s->mesh_cap; mi++) {
            const ShapeKeys* ks = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
            if (!ks || !(sk[mi] = malloc(sizeof(float) * ((size_t)ks->count + 1)))) continue;
            for (int q = 0; q < ks->count; q++) sk[mi][q] = ks->keys[q].value;
            sk[mi][ks->count] = ks->eval_time;
        }
        for (int fi = 0; fi < nf; fi++) {
            anim_evaluate_scene(s, (float)(fs + fi * step));
            scene_update_world(s);
            for (int t = 0; t < nt; t++) {
                float* out = tr[t].samples + 10 * (size_t)fi;
                if (tr[t].bone < 0) sample_node(x, tr[t].node, out);
                else sample_bone(object_armature_c(s, &s->objects[tr[t].arm_object]), tr[t].bone, out, &tr[t].sheared);
            }
            for (int j = 0; j < x->nmorphs; j++) {
                const Object* o = &s->objects[x->msrc[j].obj];
                const ShapeKeys* ks = o->mesh >= 0 ? s->meshes[o->mesh].sk : NULL;
                const ShapeKey* key = ks && x->msrc[j].key < ks->count ? &ks->keys[x->msrc[j].key] : NULL;
                mw[(size_t)j * nf + fi] = key && !key->mute ? key->value : 0.0f;
            }
        }
    }
    if (saved) {
        if (ok) {
            for (int p = 0; p < s->rig.prop_count; p++) s->rig.props[p].value = props[p];
            for (int mi = 0; mi < s->mesh_cap; mi++) {
                ShapeKeys* ks = s->meshes[mi].used ? s->meshes[mi].sk : NULL;
                if (!ks || !sk[mi]) continue;
                for (int q = 0; q < ks->count; q++) ks->keys[q].value = sk[mi][q];
                ks->eval_time = sk[mi][ks->count];
            }
        }
        anim_state_restore(s, &st); // frees st, updates the world
        for (int a = 0; a < s->armature_cap; a++)
            if (s->armatures[a].used) armature_update(&s->armatures[a]);
        scene_evaluate(s, -1);
    }
    for (int mi = 0; sk && mi < s->mesh_cap; mi++) free(sk[mi]);
    free(sk);
    free(props);
    // The tracks: a track that never changes keeps its first sample
    RTrack* rt = ok ? calloc((size_t)nt + 1, sizeof *rt) : NULL;
    ok = ok && rt;
    for (int t = 0; ok && t < nt; t++) {
        bool constant = true;
        for (int fi = 1; fi < nf && constant; fi++) constant = memcmp(tr[t].samples, tr[t].samples + 10 * (size_t)fi, sizeof(float) * 10) == 0;
        rt[t].kind = tr[t].bone < 0 ? RTRACK_NODE : RTRACK_BONE;
        rt[t].node = (uint32_t)tr[t].node;
        rt[t].bone = tr[t].bone < 0 ? 0 : (uint32_t)tr[t].bone;
        rt[t].sample_count = constant ? 1u : (uint32_t)nf;
        rt[t].samples = blob_add(x, tr[t].samples, sizeof(float) * 10 * rt[t].sample_count);
    }
    if (ok) {
        // The relocations of the tracks are inside the blob: write them as file offsets later (see layout)
        RAnim an;
        memset(&an, 0, sizeof an);
        const char* name = "Animation";
        for (int i = 0; i < s->object_count; i++) {
            const Action* a = x->exported[i] ? scene_action_c(s, s->objects[i].layer_action[0]) : NULL;
            if (a) {
                name = a->name;
                break;
            }
        }
        an.name = str_add(x, name);
        an.fps = s->fps;
        an.frame_start = fs;
        an.frame_count = (uint32_t)nf;
        an.frame_step = step;
        an.track_count = (uint32_t)nt;
        an.tracks = blob_add(x, rt, sizeof(RTrack) * (size_t)nt);
        size_t at = buf_put(&x->anims, &an, sizeof an);
        reloc(x, &x->anims, at, offsetof(RAnim, tracks));
        // The tracks' sample offsets live in the blob: relocated with the blob itself
        uint64_t base = an.tracks - 1;
        for (int t = 0; t < nt; t++) reloc(x, &x->blob, (size_t)base + sizeof(RTrack) * (size_t)t, offsetof(RTrack, samples));
        x->rep->frames = nf;
        x->rep->actions++;
        // the morphs' weights (a weight that never changes keeps its first sample)
        uint32_t anim = (uint32_t)(x->anims.len / sizeof(RAnim)) - 1;
        for (int j = 0; j < x->nmorphs; j++) {
            const float* w = &mw[(size_t)j * nf];
            bool constant = true;
            for (int fi = 1; fi < nf && constant; fi++) constant = w[fi] == w[0];
            RMorphTrack mt;
            memset(&mt, 0, sizeof mt);
            mt.anim = anim, mt.morph = (uint32_t)j;
            mt.sample_count = constant ? 1u : (uint32_t)nf;
            mt.samples = blob_add(x, w, sizeof(float) * mt.sample_count);
            size_t mat = buf_put(&x->mtracks, &mt, sizeof mt);
            if (mt.samples) reloc(x, &x->mtracks, mat, offsetof(RMorphTrack, samples));
        }
    }
    free(mw);
    free(rt);
    for (int t = 0; t < nt; t++) x->sheared_bones += tr[t].bone >= 0 && tr[t].sheared;
    for (int t = 0; t < nt; t++) free(tr[t].samples);
    free(tr);
    return ok;
}

// --- Writing ----------------------------------------------------------------------------------------------------------
static bool write_file(Rx* x, const char* path, char* err, size_t err_cap) {
    struct { const char* tag; Buf* b; size_t rec; } ch[] = {
        { "STR ", &x->strs, 1 },
        { "NODE", &x->nodes, sizeof(RNode) },     { "MESH", &x->meshes, sizeof(RMesh) },
        { "MATL", &x->mats, sizeof(RMaterial) },  { "TEXR", &x->texs, sizeof(RTexture) },
        { "SKEL", &x->skels, sizeof(RSkeleton) }, { "LGHT", &x->lights, sizeof(RLight) },
        { "CAMR", &x->cams, sizeof(RCamera) },    { "ANIM", &x->anims, sizeof(RAnim) },
        { "MRPH", &x->morphs, sizeof(RMorph) },   { "MWGT", &x->mtracks, sizeof(RMorphTrack) },
        { "BLOB", &x->blob, 1 }, // last: blob_base below
    };
    enum { NCH = sizeof ch / sizeof ch[0] };
    // Layout: header, table, then each chunk 16-byte aligned
    size_t off[NCH], at = sizeof(RAssetHeader) + sizeof(RChunk) * NCH;
    for (int i = 0; i < NCH; i++) {
        at = (at + 15) & ~(size_t)15;
        off[i] = at;
        at += ch[i].b->len;
    }
    size_t total = (at + 15) & ~(size_t)15;
    uint64_t blob_base = off[NCH - 1];
    // Relocations: relative blob offset + 1 -> file offset
    for (int r = 0; r < x->nrelocs; r++) {
        uint64_t v;
        memcpy(&v, x->relocs[r].buf->data + x->relocs[r].at, sizeof v);
        if (v) v = v - 1 + blob_base;
        memcpy(x->relocs[r].buf->data + x->relocs[r].at, &v, sizeof v);
    }
    uint8_t* out = calloc(total, 1);
    if (!out) {
        snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    RAssetHeader h;
    memset(&h, 0, sizeof h);
    memcpy(h.magic, RASSET_MAGIC, 8);
    h.version = RASSET_VERSION;
    h.chunk_count = NCH;
    h.file_size = total;
    h.axes = 0;
    h.meters_per_unit = 1.0f;
    h.source = 1;
    memcpy(out, &h, sizeof h);
    for (int i = 0; i < NCH; i++) {
        RChunk c;
        memcpy(c.tag, ch[i].tag, 4);
        c.count = (uint32_t)(ch[i].b->len / ch[i].rec);
        c.offset = off[i];
        c.size = ch[i].b->len;
        memcpy(out + sizeof h + sizeof c * (size_t)i, &c, sizeof c);
        if (ch[i].b->len) memcpy(out + off[i], ch[i].b->data, ch[i].b->len);
    }
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(out, 1, total, f) == total;
    if (f && fclose(f) != 0) ok = false;
    free(out);
    if (ok) ok = tl_replace_file(tmp, path);
    if (!ok) {
        tl_remove_file(tmp);
        snprintf(err, err_cap, TR("Não foi possível gravar %s"), path);
    }
    return ok;
}

static void rx_free(Rx* x) {
    Buf* b[] = { &x->strs, &x->blob, &x->nodes, &x->meshes, &x->mats, &x->texs, &x->skels, &x->lights, &x->cams, &x->anims,
                 &x->morphs, &x->mtracks };
    for (size_t i = 0; i < sizeof b / sizeof b[0]; i++) free(b[i]->data);
    free(x->msrc);
    free(x->exported);
    free(x->node_of);
    free(x->skel_of);
    free(x->mat_of);
    free(x->node_obj);
    free(x->imgs);
    free(x->relocs);
    free(x->node_sheared);
}

bool rasset_export_file(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoExportOptions defaults;
    if (!opt) {
        io_format_defaults(&g_io_rasset, NULL, &defaults);
        opt = &defaults;
    }
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    char dummy[8];
    if (!err || !err_cap) err = dummy, err_cap = sizeof dummy;
    err[0] = 0;
    Rx x;
    memset(&x, 0, sizeof x);
    x.s = s;
    x.opt = opt;
    x.rep = rep;
    scene_update_world(s);
    scene_evaluate(s, -1);
    int no = s->object_count;
    x.exported = io_export_object_mask(s, opt);
    x.node_of = malloc(sizeof(int) * ((size_t)no + 1));
    x.skel_of = malloc(sizeof(int) * ((size_t)no + 1));
    x.mat_of = malloc(sizeof(int) * ((size_t)s->material_count + 1));
    bool ok = x.exported && x.node_of && x.skel_of && x.mat_of;
    for (int i = 0; ok && i < no; i++) x.node_of[i] = x.skel_of[i] = -1;
    // what a game never shows stays out: meshes off in render (their own Disable in Renders, a collection's) and the
    // bones' custom shapes (a rig's widgets: Auto-Rig Pro's cs_*, Rigify's WGT-*), the Rivora Engine's report #164
    for (int i = 0; ok && i < no; i++) {
        const Object* o = &s->objects[i];
        if (!x.exported[i] || !object_has_mesh(o)) continue;
        bool off = o->hide_render || o->coll_hide_render || o->rl_excluded;
        for (int a = 0; !off && a < s->armature_cap; a++)
            for (int b = 0; s->armatures[a].used && !off && b < s->armatures[a].bone_count; b++)
                off = s->armatures[a].bones[b].shape_object[0] && strcmp(s->armatures[a].bones[b].shape_object, o->name) == 0;
        if (off) x.exported[i] = false, rep->skipped++;
    }
    for (int i = 0; ok && i < s->material_count; i++) x.mat_of[i] = -2;
    buf_put(&x.strs, "", 1); // offset 0: the empty name
    for (int i = 0; ok && i < no; i++)
        if (x.exported[i]) ok = add_node(&x, i);
    // Skeletons first (the skinned meshes point to them)
    for (int ni = 0; ok && ni < x.nnodes; ni++) {
        const Object* o = &s->objects[x.node_obj[ni]];
        if (o->type != OBJ_ARMATURE || !opt->armatures) continue;
        int k = add_skeleton(&x, x.node_obj[ni]);
        if (k >= 0) node_at(&x, ni)->kind = RNODE_SKELETON, node_at(&x, ni)->ref = k;
    }
    for (int ni = 0; ok && ni < x.nnodes; ni++) {
        int oi = x.node_obj[ni];
        Object* o = &s->objects[oi];
        rep->objects++;
        int ref = -1, kind = RNODE_EMPTY;
        if (object_has_mesh(o)) {
            int ao = o->deform_armature;
            bool skinned = !opt->apply_deform && opt->armatures && o->deform_modifier && ao >= 0 && ao < no && x.exported[ao] &&
                           x.skel_of[ao] >= 0 && s->meshes[o->mesh].vgroup_count > 0;
            mat4 bind = mat4_identity();
            const Armature* a = NULL;
            int rigid = -1;
            if (skinned) {
                a = object_armature_c(s, &s->objects[ao]);
                bind = local_of(object_matrix(&s->objects[ao]), object_matrix(o));
            } else if (!opt->apply_deform && opt->armatures && !o->deform_modifier && (rigid = rigid_bone_of(&x, oi, &ao)) >= 0) {
                // a piece on a bone: its place with the bone at rest (bind = rest * pose^-1 * the place now, armature space)
                a = object_armature_c(s, &s->objects[ao]);
                mat4 pinv;
                if (!mat4_inverse(a->bones[rigid].pose, &pinv)) pinv = mat4_identity();
                bind = mat4_mul(a->bones[rigid].rest, mat4_mul(pinv, local_of(object_matrix(&s->objects[ao]), object_matrix(o))));
                skinned = true;
            }
            ref = add_mesh(&x, oi, skinned ? x.skel_of[ao] : -1, a, bind, rigid);
            kind = ref >= 0 ? RNODE_MESH : RNODE_EMPTY;
        } else if (o->type == OBJ_CAMERA && opt->cameras) {
            ref = add_camera(&x, o), kind = RNODE_CAMERA;
        } else if (o->type == OBJ_LIGHT && opt->lights) {
            ref = add_light(&x, o), kind = RNODE_LIGHT;
        } else {
            continue;
        }
        node_at(&x, ni)->kind = (uint32_t)kind;
        node_at(&x, ni)->ref = ref;
    }
    if (ok && opt->animation) ok = add_animation(&x);
    Buf* all[] = { &x.strs, &x.blob, &x.nodes, &x.meshes, &x.mats, &x.texs, &x.skels, &x.lights, &x.cams, &x.anims };
    for (size_t i = 0; i < sizeof all / sizeof all[0]; i++) ok = ok && !all[i]->fail;
    if (ok) ok = write_file(&x, path, err, err_cap);
    else if (!err[0]) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
    if (ok) {
        if (x.shape_keys) io_report_warn(rep, TR("%d malhas com shape keys: a versão 1 do .rasset grava só a malha base"), x.shape_keys);
        if (x.bbones) io_report_warn(rep, TR("%d armatures com B-Bones exportadas como ossos comuns"), x.bbones);
        if (x.approx) io_report_warn(rep, TR("%d materiais aproximados (nodes que o PBR não descreve)"), x.approx);
        int sn = 0;
        for (int i = 0; x.node_sheared && i < x.nnodes; i++) sn += x.node_sheared[i];
        if (sn + x.sheared_bones)
            io_report_warn(rep, TR("%d objetos e ossos com cisalhamento (pai com escala não uniforme): o TRS do .rasset aproxima"), sn + x.sheared_bones);
        if (x.missing_images) io_report_warn(rep, TR("%d imagens não encontradas no disco (só o caminho foi gravado)"), x.missing_images);
    }
    rx_free(&x);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

// --- Reading ------------------------------------------------------------------------------------------------------------
static bool fail(char* err, size_t cap, const char* what) {
    if (err && cap) snprintf(err, cap, TR("Arquivo .rasset danificado: %s"), what);
    return false;
}

static bool range_ok(const RAssetView* v, uint64_t off, uint64_t n) { return off <= v->size && n <= v->size - off; }

bool rasset_view(const void* data, size_t size, RAssetView* v, char* err, size_t err_cap) {
    memset(v, 0, sizeof *v);
    v->data = data;
    v->size = size;
    if (size < sizeof(RAssetHeader) || memcmp(data, RASSET_MAGIC, 8) != 0) return fail(err, err_cap, TR("não é um .rasset"));
    const RAssetHeader* h = data;
    v->hdr = h;
    if (h->version < 1 || h->version > RASSET_VERSION) {
        if (err && err_cap) snprintf(err, err_cap, TR("Versão %u do .rasset é mais nova que esta (%d)"), h->version, RASSET_VERSION);
        return false;
    }
    if (h->file_size > size || !range_ok(v, sizeof *h, (uint64_t)h->chunk_count * sizeof(RChunk))) return fail(err, err_cap, TR("tamanho"));
    const RChunk* ch = (const RChunk*)((const uint8_t*)data + sizeof *h);
    struct { const char* tag; const void** p; uint32_t* n; size_t rec; } known[] = {
        { "NODE", (const void**)&v->nodes, &v->node_count, sizeof(RNode) },
        { "MESH", (const void**)&v->meshes, &v->mesh_count, sizeof(RMesh) },
        { "MATL", (const void**)&v->materials, &v->material_count, sizeof(RMaterial) },
        { "TEXR", (const void**)&v->textures, &v->texture_count, sizeof(RTexture) },
        { "SKEL", (const void**)&v->skeletons, &v->skeleton_count, sizeof(RSkeleton) },
        { "LGHT", (const void**)&v->lights, &v->light_count, sizeof(RLight) },
        { "CAMR", (const void**)&v->cameras, &v->camera_count, sizeof(RCamera) },
        { "ANIM", (const void**)&v->anims, &v->anim_count, sizeof(RAnim) },
        { "MRPH", (const void**)&v->morphs, &v->morph_count, sizeof(RMorph) },
        { "MWGT", (const void**)&v->morph_tracks, &v->morph_track_count, sizeof(RMorphTrack) },
    };
    for (uint32_t i = 0; i < h->chunk_count; i++) {
        const RChunk* c = &ch[i];
        if (!range_ok(v, c->offset, c->size) || (c->offset & 15)) return fail(err, err_cap, TR("tabela de blocos"));
        if (memcmp(c->tag, "STR ", 4) == 0) {
            v->strs = (const char*)data + c->offset;
            v->str_size = (size_t)c->size;
            continue;
        }
        for (size_t k = 0; k < sizeof known / sizeof known[0]; k++) {
            if (memcmp(c->tag, known[k].tag, 4) != 0) continue;
            if (c->count && c->size / c->count < known[k].rec) return fail(err, err_cap, known[k].tag);
            *known[k].p = c->count ? (const uint8_t*)data + c->offset : NULL;
            *known[k].n = c->count;
        }
    }
    if (!v->strs || !v->str_size || v->strs[v->str_size - 1] != 0) return fail(err, err_cap, "STR");
#define NAME_OK(o) ((o) < v->str_size)
#define ARR_OK(o, n) ((o) == 0 ? (n) == 0 : ((o) & 3) == 0 && range_ok(v, (o), (n)))
    for (uint32_t i = 0; i < v->node_count; i++) {
        const RNode* n = &v->nodes[i];
        if (!NAME_OK(n->name) || n->parent >= (int32_t)i || n->parent < -1) return fail(err, err_cap, "NODE");
        uint32_t lim = n->kind == RNODE_MESH ? v->mesh_count : n->kind == RNODE_SKELETON ? v->skeleton_count
                     : n->kind == RNODE_LIGHT ? v->light_count : n->kind == RNODE_CAMERA ? v->camera_count : 0;
        if (n->kind > RNODE_CAMERA || (n->kind != RNODE_EMPTY && (n->ref < 0 || (uint32_t)n->ref >= lim))) return fail(err, err_cap, "NODE");
    }
    for (uint32_t i = 0; i < v->skeleton_count; i++) {
        const RSkeleton* k = &v->skeletons[i];
        if (!NAME_OK(k->name) || !ARR_OK(k->bones, (uint64_t)k->bone_count * sizeof(RBone))) return fail(err, err_cap, "SKEL");
        const RBone* b = rasset_at(v, k->bones);
        for (uint32_t j = 0; j < k->bone_count; j++)
            if (!NAME_OK(b[j].name) || b[j].parent >= (int32_t)k->bone_count || b[j].parent < -1) return fail(err, err_cap, "SKEL");
    }
    for (uint32_t i = 0; i < v->texture_count; i++) {
        const RTexture* t = &v->textures[i];
        if (!NAME_OK(t->name) || !NAME_OK(t->path) || !NAME_OK(t->ext) || (t->data && !range_ok(v, t->data, t->size)))
            return fail(err, err_cap, "TEXR");
    }
    for (uint32_t i = 0; i < v->material_count; i++) {
        const RMaterial* m = &v->materials[i];
        if (!NAME_OK(m->name)) return fail(err, err_cap, "MATL");
        for (int k = 0; k < RTEX_COUNT; k++)
            if (m->tex[k] < -1 || m->tex[k] >= (int32_t)v->texture_count) return fail(err, err_cap, "MATL");
    }
    for (uint32_t i = 0; i < v->mesh_count; i++) {
        const RMesh* m = &v->meshes[i];
        uint64_t nv = m->vertex_count;
        bool skin = m->flags & RMESH_SKIN;
        if (!NAME_OK(m->name) || m->index_count % 3 || !m->positions || !ARR_OK(m->positions, nv * 12) ||
            !ARR_OK(m->normals, m->normals ? nv * 12 : 0) || !ARR_OK(m->uvs, m->uvs ? nv * 8 : 0) ||
            !ARR_OK(m->indices, (uint64_t)m->index_count * 4) || !ARR_OK(m->submeshes, (uint64_t)m->submesh_count * sizeof(RSubmesh)) ||
            !ARR_OK(m->source, m->source ? nv * 4 : 0) || (skin && (m->skeleton < 0 || (uint32_t)m->skeleton >= v->skeleton_count ||
            !ARR_OK(m->joints, nv * 8) || !ARR_OK(m->weights, nv * 16))))
            return fail(err, err_cap, "MESH");
        const uint32_t* idx = rasset_at(v, m->indices);
        for (uint32_t k = 0; k < m->index_count; k++)
            if (idx[k] >= m->vertex_count) return fail(err, err_cap, "MESH");
        const RSubmesh* sm = rasset_at(v, m->submeshes);
        for (uint32_t k = 0; k < m->submesh_count; k++)
            if ((uint64_t)sm[k].first_index + sm[k].index_count > m->index_count || sm[k].material < -1 ||
                sm[k].material >= (int32_t)v->material_count)
                return fail(err, err_cap, "MESH");
        if (skin) {
            const uint16_t* j = rasset_at(v, m->joints);
            uint32_t bc = v->skeletons[m->skeleton].bone_count;
            for (uint64_t k = 0; k < nv * 4; k++)
                if (j[k] >= bc && bc) return fail(err, err_cap, "MESH");
        }
    }
    for (uint32_t i = 0; i < v->light_count; i++)
        if (!NAME_OK(v->lights[i].name) || v->lights[i].type > RLIGHT_AREA) return fail(err, err_cap, "LGHT");
    for (uint32_t i = 0; i < v->camera_count; i++)
        if (!NAME_OK(v->cameras[i].name) || v->cameras[i].type > RCAM_PANORAMIC) return fail(err, err_cap, "CAMR");
    for (uint32_t i = 0; i < v->anim_count; i++) {
        const RAnim* a = &v->anims[i];
        if (!NAME_OK(a->name) || !ARR_OK(a->tracks, (uint64_t)a->track_count * sizeof(RTrack))) return fail(err, err_cap, "ANIM");
        const RTrack* t = rasset_at(v, a->tracks);
        for (uint32_t k = 0; k < a->track_count; k++) {
            bool ok = t[k].node < v->node_count && (t[k].sample_count == 1 || t[k].sample_count == a->frame_count) &&
                      ARR_OK(t[k].samples, (uint64_t)t[k].sample_count * 40);
            if (ok && t[k].kind == RTRACK_BONE) {
                const RNode* n = &v->nodes[t[k].node];
                ok = n->kind == RNODE_SKELETON && t[k].bone < v->skeletons[n->ref].bone_count;
            } else if (ok) {
                ok = t[k].kind == RTRACK_NODE;
            }
            if (!ok) return fail(err, err_cap, "ANIM");
        }
    }
    for (uint32_t i = 0; i < v->morph_count; i++) {
        const RMorph* m = &v->morphs[i];
        if (!NAME_OK(m->name) || m->mesh >= v->mesh_count || !ARR_OK(m->deltas, (uint64_t)v->meshes[m->mesh].vertex_count * 12))
            return fail(err, err_cap, "MRPH");
    }
    for (uint32_t i = 0; i < v->morph_track_count; i++) {
        const RMorphTrack* t = &v->morph_tracks[i];
        if (t->anim >= v->anim_count || t->morph >= v->morph_count ||
            (t->sample_count != 1 && t->sample_count != v->anims[t->anim].frame_count) || !ARR_OK(t->samples, (uint64_t)t->sample_count * 4))
            return fail(err, err_cap, "MWGT");
    }
#undef NAME_OK
#undef ARR_OK
    return true;
}

const char* rasset_str(const RAssetView* v, uint32_t off) { return off < v->str_size ? v->strs + off : ""; }

const void* rasset_at(const RAssetView* v, uint64_t off) { return off && off < v->size ? v->data + off : NULL; }

void rasset_trs_matrix(const float t[3], const float r[4], const float s[3], float out[16]) {
    float q[4] = { r[3], r[0], r[1], r[2] }; // w x y z
    mat4 m = mat4_mul(mat4_translate(v3(t[0], t[1], t[2])), mat4_mul(mat4_from_quat(q), mat4_scale(v3(s[0], s[1], s[2]))));
    memcpy(out, m.m, sizeof m.m);
}

// --- The format entry ------------------------------------------------------------------------------------------------------
const IoFormat g_io_rasset = {
    .id = IO_FMT_RASSET,
    .category = IO_CAT_SPECIAL,
    .name = "Rivora Engine (.rasset)",
    .extensions = "rasset",
    .tooltip = N_("Malhas, materiais, esqueletos, animação, luzes e câmeras para a Rivora Engine"),
    .can_import = false,
    .can_export = true,
    .export_file = rasset_export_file,
    .export_opts = IO_OPT_SELECTED_ONLY | IO_OPT_VISIBLE_ONLY | IO_OPT_MATERIALS | IO_OPT_ANIMATION | IO_OPT_ARMATURES |
                   IO_OPT_CAMERAS | IO_OPT_LIGHTS | IO_OPT_NORMALS | IO_OPT_UVS | IO_OPT_APPLY_DEFORM | IO_OPT_FRAME_RANGE,
};

// glTF import (io_gltf.h), following Blender's importer (io_scene_gltf2/blender/imp) with its default settings:
// the tree of "virtual nodes" (vnode.py: armatures at the deepest common ancestor of each skin's joints, skinned
// meshes moved under their armature, one kind of data per object, the camera/light correction, the bind pose guessed
// from the inverse bind matrices, the BLENDER bone heuristic), meshes per primitive (mesh.py: the vertices each
// primitive uses, optional merging, skinned into the bind pose, smooth faces from the normals), materials (one
// Principled BSDF with the factors as Multiply nodes), cameras, KHR_lights_punctual (683 lm/W) and one action per
// animation and object (frames = seconds * fps). The file is read into a scene of its own and appended by
// io_import_finish.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "i18n.h"
#include "tasks.h"
#include "image.h"
#include "io_gltf_internal.h"
#include "shapekey.h"
#include "nodes.h"
#include "platform.h"

enum { VN_OBJECT = 0, VN_BONE = 1, VN_ROOT = 2 };

typedef struct VNode {
    int gnode;                 // glTF node (-1: made by the import)
    const char* name;          // glTF name (NULL)
    char default_name[48];
    int parent;                // vnode (-1: the root)
    int* kids;
    int nkids, capkids;
    int type;                  // VN_*
    bool is_arma;
    char arma_name[TL_NAME_LEN];
    vec3 t, s;                 // base TRS (Tlender axes)
    float r[4];
    float ra[4], rb[4];        // Blender's rotation_after / rotation_before
    int mesh_node, camera_node, light_node; // the glTF node whose mesh / camera / light this vnode holds (-1)
    int bone_arma;             // bones: their armature vnode
    vec3 bind_t, edit_t;
    float bind_r[4], edit_r[4];
    float bone_length;
    mat4 bind_arma, edit_arma;
    bool has_ib;
    mat4 ib;
    bool in_scene;             // in the default scene (or in none: an orphan)
    int object;                // Tlender object (-1)
    int bone;                  // bones: index in the armature (-1)
} VNode;

typedef struct MeshMade {
    int gmesh, skin;
    int mesh;                  // tmp scene mesh
    int slots[TL_MAX_SLOTS], nslots;
} MeshMade;

typedef struct Imp {
    GltfDoc* d;
    Scene* s;                  // the import scene
    const Scene* dst;
    const IoImportOptions* opt;
    IoReport* rep;
    VNode* vn;
    int nvn, capvn;
    float fps;
    int* mat_of;               // glTF material -> tmp material (-2: not made yet, -1: failed)
    char (*img_path)[TL_IMAGE_PATH_LEN];
    uint8_t* img_state;        // 0 unresolved, 1 ok, 2 none
    MeshMade* made;
    int nmade, capmade;
    bool* node_animated;
    char image_dir[1024];
    int image_dir_state;       // 0 not made, 1 ok, 2 failed
    const char* image_dir_opt;
    // Report counters
    int shape_keys;        // morph targets made shape keys
    int skipped_prims, morph_meshes, vcolor_prims, extra_uvs, other_texcoord, occlusion, unlit, specgloss;
    int ortho_cams, other_scene_nodes, unsupported_images, missing_images, extracted_images, weight_channels;
    int pointer_channels, too_many_slots, loose_verts, texture_factor_lost, sheen_tex, spec_tex;
    int instancing, volume;
} Imp;

// --- Small math ---------------------------------------------------------------------------------

static void qset(float q[4], const float v[4]) { memcpy(q, v, 4 * sizeof(float)); }
static void qmul(const float a[4], const float b[4], float out[4]) { quat_mul(a, b, out); }
static void qinv(const float q[4], float out[4]) { quat_conjugate(q, out); }
static vec3 qrot(const float q[4], vec3 v) { return mat4_mul_dir(mat4_from_quat(q), v); }

// Blender's scale_rot_swap_matrix: the scale axes swapped by a rotation that is a signed axis permutation.
static vec3 scale_swap(const float rb[4], vec3 s) {
    mat4 m = mat4_from_quat(rb);
    float R[3][3];
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 3; c++) R[r][c] = m.m[c * 4 + r];
    int col[3];
    int i = fabsf(R[0][0]) >= fabsf(R[0][1]) && fabsf(R[0][0]) >= fabsf(R[0][2]) ? 0 : fabsf(R[0][1]) >= fabsf(R[0][2]) ? 1 : 2;
    int j = fabsf(R[1][(i + 1) % 3]) >= fabsf(R[1][(i + 2) % 3]) ? (i + 1) % 3 : (i + 2) % 3;
    col[0] = i;
    col[1] = j;
    col[2] = 3 - i - j;
    // m = |P^T|: out[c] = s[r] where row r of P has its entry at column c
    float in[3] = { s.x, s.y, s.z }, out[3];
    for (int r = 0; r < 3; r++) out[col[r]] = in[r];
    return v3(out[0], out[1], out[2]);
}

static void vn_trs(const VNode* v, vec3* t, float r[4], vec3* s) {
    *t = qrot(v->ra, v->t);
    float tmp[4];
    qmul(v->ra, v->r, tmp);
    qmul(tmp, v->rb, r);
    quat_normalize(r);
    *s = scale_swap(v->rb, v->s);
}

static mat4 tr_matrix(vec3 t, const float q[4]) {
    mat4 m = mat4_from_quat(q);
    m.m[12] = t.x;
    m.m[13] = t.y;
    m.m[14] = t.z;
    return m;
}

// --- VNodes ---------------------------------------------------------------------------------

static int vn_new(Imp* c) {
    if (c->nvn == c->capvn) {
        int nc = c->capvn ? c->capvn * 2 : 64;
        VNode* n = realloc(c->vn, sizeof *n * (size_t)nc);
        if (!n) return -1;
        c->vn = n;
        c->capvn = nc;
    }
    VNode* v = &c->vn[c->nvn];
    memset(v, 0, sizeof *v);
    v->gnode = -1;
    v->parent = -1;
    v->s = v3(1, 1, 1);
    quat_identity(v->r);
    quat_identity(v->ra);
    quat_identity(v->rb);
    quat_identity(v->bind_r);
    quat_identity(v->edit_r);
    v->mesh_node = v->camera_node = v->light_node = -1;
    v->bone_arma = -1;
    v->object = -1;
    v->bone = -1;
    v->bind_arma = v->edit_arma = mat4_identity();
    return c->nvn++;
}

static bool vn_add_kid(Imp* c, int parent, int kid) {
    VNode* p = &c->vn[parent];
    if (p->nkids == p->capkids) {
        int nc = p->capkids ? p->capkids * 2 : 4;
        int* n = realloc(p->kids, sizeof *n * (size_t)nc);
        if (!n) return false;
        p->kids = n;
        p->capkids = nc;
    }
    p->kids[p->nkids++] = kid;
    c->vn[kid].parent = parent;
    return true;
}

static void vn_remove_kid(Imp* c, int parent, int kid) {
    VNode* p = &c->vn[parent];
    for (int i = 0; i < p->nkids; i++)
        if (p->kids[i] == kid) {
            memmove(p->kids + i, p->kids + i + 1, sizeof(int) * (size_t)(p->nkids - i - 1));
            p->nkids--;
            return;
        }
}

// Blender's local_rotation: (world) = (world) @ rot without moving the children.
static void local_rotation(Imp* c, int v, const float rot[4]) {
    float tmp[4];
    qmul(c->vn[v].rb, rot, tmp);
    qset(c->vn[v].rb, tmp);
    float inv[4];
    qinv(rot, inv);
    for (int i = 0; i < c->vn[v].nkids; i++) {
        VNode* k = &c->vn[c->vn[v].kids[i]];
        qmul(inv, k->ra, tmp);
        qset(k->ra, tmp);
    }
}

static int path_from_root(const Imp* c, int v, int* out, int cap) {
    int n = 0;
    for (int x = v; x >= 0 && n < cap; x = c->vn[x].parent) out[n++] = x;
    for (int i = 0; i < n / 2; i++) {
        int t = out[i];
        out[i] = out[n - 1 - i];
        out[n - 1 - i] = t;
    }
    return n;
}

#define VN_ROOT_ID 0 // the dummy root is vnode 0; glTF node i is vnode i + 1
static int vn_of_node(int gnode) { return gnode + 1; }

static bool build_vnodes(Imp* c) {
    const GltfDoc* d = c->d;
    int nn = (int)json_len(d->nodes);
    if (vn_new(c) != VN_ROOT_ID) return false;
    c->vn[VN_ROOT_ID].type = VN_ROOT;
    snprintf(c->vn[VN_ROOT_ID].default_name, sizeof c->vn[VN_ROOT_ID].default_name, "Root");
    for (int i = 0; i < nn; i++) {
        int vi = vn_new(c);
        if (vi < 0) return false;
        VNode* v = &c->vn[vi];
        const JsonValue* n = json_at(d->nodes, (size_t)i);
        v->gnode = i;
        v->name = json_get_str(n, "name", NULL);
        if (v->name && !v->name[0]) v->name = NULL;
        snprintf(v->default_name, sizeof v->default_name, "Node_%d", i);
        float m[16];
        if (json_get_floats(n, "matrix", m, 16) == 16) {
            gltf_decompose(gltf_matrix_in(m), &v->t, v->r, &v->s);
        } else {
            float t[3] = { 0, 0, 0 }, r[4] = { 0, 0, 0, 1 }, s[3] = { 1, 1, 1 };
            json_get_floats(n, "translation", t, 3);
            json_get_floats(n, "rotation", r, 4);
            json_get_floats(n, "scale", s, 3);
            v->t = gltf_loc_in(t);
            gltf_quat_in(r, v->r);
            quat_normalize(v->r);
            v->s = gltf_scale_in(s);
        }
        if (json_get_int(n, "mesh", -1) >= 0) {
            if (json_get(json_get(n, "extensions"), "EXT_mesh_gpu_instancing")) c->instancing++;
            v->mesh_node = i;
        }
        if (json_get_int(n, "camera", -1) >= 0) v->camera_node = i;
        if (json_get(json_get(n, "extensions"), "KHR_lights_punctual")) v->light_node = i;
    }
    for (int i = 0; i < nn; i++) {
        const JsonValue* kids = json_get(json_at(d->nodes, (size_t)i), "children");
        for (size_t k = 0; k < json_len(kids); k++) {
            int ch = json_int(json_at(kids, k), -1);
            if (ch < 0 || ch >= nn || ch == i || c->vn[vn_of_node(ch)].parent >= 0) continue; // invalid or a second parent
            // Refuse cycles: ch must not be an ancestor of i
            bool cycle = false;
            for (int x = vn_of_node(i); x >= 0; x = c->vn[x].parent)
                if (x == vn_of_node(ch)) cycle = true;
            if (cycle || !vn_add_kid(c, vn_of_node(i), vn_of_node(ch))) continue;
        }
    }
    for (int i = 0; i < nn; i++)
        if (c->vn[vn_of_node(i)].parent < 0 && !vn_add_kid(c, VN_ROOT_ID, vn_of_node(i))) return false;
    // Scenes: the default scene's nodes (and orphans) are imported
    int scene = json_get_int(d->root, "scene", json_len(d->scenes) ? 0 : -1);
    bool* in_any = calloc((size_t)nn + 1, 1);
    bool* in_def = calloc((size_t)nn + 1, 1);
    if (!in_any || !in_def) {
        free(in_any);
        free(in_def);
        return false;
    }
    int* stack = malloc(sizeof(int) * ((size_t)nn + 1));
    for (int si = 0; si < (int)json_len(d->scenes) && stack; si++) {
        const JsonValue* roots = json_get(json_at(d->scenes, (size_t)si), "nodes");
        int top = 0;
        for (size_t k = 0; k < json_len(roots); k++) {
            int r = json_int(json_at(roots, k), -1);
            if (r >= 0 && r < nn && top < nn) stack[top++] = r;
        }
        while (top > 0) {
            int g = stack[--top];
            if (si == scene ? in_def[g] : false) continue;
            in_any[g] = true;
            if (si == scene) in_def[g] = true;
            VNode* v = &c->vn[vn_of_node(g)];
            for (int k = 0; k < v->nkids && top < nn; k++) stack[top++] = c->vn[v->kids[k]].gnode;
        }
    }
    free(stack);
    for (int i = 0; i < nn; i++) {
        c->vn[vn_of_node(i)].in_scene = in_def[i] || !in_any[i];
        if (!c->vn[vn_of_node(i)].in_scene) c->other_scene_nodes++;
    }
    c->vn[VN_ROOT_ID].in_scene = true;
    free(in_any);
    free(in_def);
    return true;
}

// Blender's mark_bones_and_armas
static bool mark_bones(Imp* c) {
    const GltfDoc* d = c->d;
    int nn = (int)json_len(d->nodes);
    int* path = malloc(sizeof(int) * ((size_t)c->nvn + 1));
    int* best = malloc(sizeof(int) * ((size_t)c->nvn + 1));
    if (!path || !best) {
        free(path);
        free(best);
        return false;
    }
    for (int si = 0; si < (int)json_len(d->skins); si++) {
        const JsonValue* sk = json_at(d->skins, (size_t)si);
        const JsonValue* joints = json_get(sk, "joints");
        int nb = 0;
        int list[2] = { -1, json_get_int(sk, "skeleton", -1) };
        for (size_t k = 0; k <= json_len(joints); k++) {
            int g = k < json_len(joints) ? json_int(json_at(joints, k), -1) : list[1];
            if (g < 0 || g >= nn) continue;
            int n = path_from_root(c, vn_of_node(g), path, c->nvn);
            if (!nb) {
                memcpy(best, path, sizeof(int) * (size_t)n);
                nb = n;
            } else {
                int i = 0;
                while (i < nb && i < n && best[i] == path[i]) i++;
                nb = i;
            }
        }
        if (!nb) continue;
        int arma = best[nb - 1];
        for (size_t k = 0; k < json_len(joints); k++)
            if (json_int(json_at(joints, k), -1) + 1 == arma) {
                arma = c->vn[arma].parent;
                break;
            }
        if (arma < 0) arma = VN_ROOT_ID;
        VNode* a = &c->vn[arma];
        if (a->type != VN_BONE) {
            a->type = VN_OBJECT;
            a->is_arma = true;
            snprintf(a->arma_name, sizeof a->arma_name, "%s", json_get_str(sk, "name", "Armature")[0] ? json_get_str(sk, "name", "Armature") : "Armature");
            if (arma == VN_ROOT_ID) a->in_scene = true;
        }
        for (size_t k = 0; k < json_len(joints); k++) {
            int g = json_int(json_at(joints, k), -1);
            if (g < 0 || g >= nn) continue;
            for (int j = vn_of_node(g); j >= 0 && j != arma; j = c->vn[j].parent) {
                c->vn[j].type = VN_BONE;
                c->vn[j].is_arma = false;
            }
        }
    }
    free(path);
    free(best);
    // The armature of each bone (depth first)
    int* stack = malloc(sizeof(int) * 2 * ((size_t)c->nvn + 1));
    if (!stack) return false;
    int top = 0;
    stack[top++] = VN_ROOT_ID;
    stack[top++] = -1;
    while (top > 0) {
        int cur = stack[--top], v = stack[--top];
        VNode* n = &c->vn[v];
        if (n->is_arma) cur = v;
        else if (n->type == VN_BONE) n->bone_arma = cur;
        else cur = -1;
        for (int k = n->nkids - 1; k >= 0; k--) {
            stack[top++] = n->kids[k];
            stack[top++] = cur;
        }
    }
    free(stack);
    // Bones without an armature (a joint list that runs through another skin's bones): plain objects
    for (int i = 0; i < c->nvn; i++)
        if (c->vn[i].type == VN_BONE && c->vn[i].bone_arma < 0) c->vn[i].type = VN_OBJECT;
    return true;
}

static int node_skin(const Imp* c, int gnode) { return json_get_int(gltf_item(c->d->nodes, gnode), "skin", -1); }

// Blender's move_skinned_meshes
static bool move_skinned(Imp* c) {
    int n0 = c->nvn;
    for (int id = 0; id < n0; id++) {
        VNode* v = &c->vn[id];
        if (v->mesh_node < 0) continue;
        int skin = node_skin(c, v->mesh_node);
        const JsonValue* joints = json_get(gltf_item(c->d->skins, skin), "joints");
        int j0 = json_int(json_at(joints, 0), -1);
        if (skin < 0 || j0 < 0 || j0 >= (int)json_len(c->d->nodes)) continue;
        int arma = c->vn[vn_of_node(j0)].bone_arma;
        if (arma < 0) continue;
        bool animated = v->gnode >= 0 && c->node_animated[v->gnode];
        bool ok = !animated && v->type == VN_OBJECT && !v->is_arma && !v->nkids && v->camera_node < 0 && v->light_node < 0;
        if (ok) {
            if (v->parent != arma) {
                vn_remove_kid(c, v->parent, id);
                if (!vn_add_kid(c, arma, id)) return false;
            }
            v = &c->vn[id];
            v->t = v3(0, 0, 0);
            quat_identity(v->r);
            v->s = v3(1, 1, 1);
            continue;
        }
        int ni = vn_new(c);
        if (ni < 0) return false;
        v = &c->vn[id];
        VNode* nv = &c->vn[ni];
        snprintf(nv->default_name, sizeof nv->default_name, "%s.skinned", v->default_name);
        nv->mesh_node = v->mesh_node;
        nv->in_scene = v->in_scene;
        v->mesh_node = -1;
        if (!vn_add_kid(c, arma, ni)) return false;
    }
    return true;
}

// Blender's fixup_multitype_nodes: one kind of data per object, none on bones and armatures.
static bool fixup_multitype(Imp* c) {
    int n0 = c->nvn;
    for (int id = 0; id < n0; id++) {
        bool needs_move = c->vn[id].is_arma || c->vn[id].type == VN_BONE;
        const char* suffix[3] = { ".mesh", ".camera", ".light" };
        for (int k = 0; k < 3; k++) {
            VNode* v = &c->vn[id];
            int* src = k == 0 ? &v->mesh_node : k == 1 ? &v->camera_node : &v->light_node;
            if (*src < 0) continue;
            if (needs_move) {
                int ni = vn_new(c); // may move the array
                if (ni < 0) return false;
                v = &c->vn[id];
                src = k == 0 ? &v->mesh_node : k == 1 ? &v->camera_node : &v->light_node;
                VNode* nv = &c->vn[ni];
                snprintf(nv->default_name, sizeof nv->default_name, "%.38s%s", v->default_name, suffix[k]);
                int* dstf = k == 0 ? &nv->mesh_node : k == 1 ? &nv->camera_node : &nv->light_node;
                *dstf = *src;
                *src = -1;
                nv->in_scene = v->in_scene;
                if (!vn_add_kid(c, id, ni)) return false;
            }
            needs_move = true;
        }
    }
    return true;
}

static void correct_cameras_lights(Imp* c) {
    for (int id = 0; id < c->nvn; id++)
        if (c->vn[id].camera_node >= 0 || c->vn[id].light_node >= 0) local_rotation(c, id, GLTF_QX90);
}

// Blender's pick_bind_pose (guess_original_bind_pose on)
static void pick_bind_pose(Imp* c) {
    const GltfDoc* d = c->d;
    int nn = (int)json_len(d->nodes);
    c->vn[VN_ROOT_ID].has_ib = true;
    c->vn[VN_ROOT_ID].ib = mat4_identity();
    for (int si = 0; si < (int)json_len(d->skins); si++) {
        const JsonValue* sk = json_at(d->skins, (size_t)si);
        int acc = json_get_int(sk, "inverseBindMatrices", -1);
        if (acc < 0) continue;
        const JsonValue* joints = json_get(sk, "joints");
        int skel = json_get_int(sk, "skeleton", -1);
        if (skel >= 0 && skel < nn) {
            int sv = vn_of_node(skel);
            for (size_t k = 0; k < json_len(joints); k++)
                if (json_int(json_at(joints, k), -1) == skel) sv = c->vn[sv].parent;
            if (sv >= 0 && !c->vn[sv].has_ib) {
                c->vn[sv].has_ib = true;
                c->vn[sv].ib = mat4_identity();
            }
        }
        int count, comps;
        float* m = gltf_read_floats(d, acc, &count, &comps);
        if (!m || comps != 16) {
            free(m);
            continue;
        }
        for (size_t k = 0; k < json_len(joints) && (int)k < count; k++) {
            int g = json_int(json_at(joints, k), -1);
            if (g < 0 || g >= nn) continue;
            c->vn[vn_of_node(g)].has_ib = true;
            c->vn[vn_of_node(g)].ib = gltf_matrix_in(m + k * 16);
        }
        free(m);
    }
    for (int id = 0; id < c->nvn; id++) {
        VNode* v = &c->vn[id];
        if (v->type != VN_BONE) continue;
        v->bind_t = v->t;
        qset(v->bind_r, v->r);
        if (v->has_ib && v->parent >= 0 && c->vn[v->parent].has_ib) {
            mat4 inv;
            if (mat4_inverse(v->ib, &inv)) {
                mat4 local = mat4_mul(c->vn[v->parent].ib, inv);
                vec3 s;
                gltf_decompose(local, &v->bind_t, v->bind_r, &s);
            }
        }
        v->edit_t = v->bind_t;
        qset(v->edit_r, v->bind_r);
    }
}

#define MIN_BONE_LENGTH 0.004f

static float pick_bone_length(const Imp* c, int id) {
    const VNode* v = &c->vn[id];
    float best = -1.0f;
    for (int k = 0; k < v->nkids; k++) {
        const VNode* ch = &c->vn[v->kids[k]];
        if (ch->type != VN_BONE) continue;
        float l = v3_len(ch->edit_t);
        if (l > MIN_BONE_LENGTH && (best < 0 || l < best)) best = l;
    }
    if (best > 0) return best;
    if (v->parent >= 0 && c->vn[v->parent].type == VN_BONE) return c->vn[v->parent].bone_length;
    float l = v3_len(v->edit_t);
    return l > MIN_BONE_LENGTH ? l : 1.0f;
}

// Blender's prettify_bones with the BLENDER heuristic (+90 degrees about X: the glTF joint's Y axis is the bone's).
static bool prettify_bones(Imp* c) {
    int* stack = malloc(sizeof(int) * ((size_t)c->nvn + 1));
    if (!stack) return false;
    int top = 0;
    stack[top++] = VN_ROOT_ID;
    float inv[4];
    qinv(GLTF_QX90, inv);
    while (top > 0) {
        int id = stack[--top];
        VNode* v = &c->vn[id];
        if (v->type == VN_BONE) {
            v->bone_length = pick_bone_length(c, id);
            float tmp[4];
            qmul(v->edit_r, GLTF_QX90, tmp);
            qset(v->edit_r, tmp);
            for (int k = 0; k < v->nkids; k++) {
                VNode* ch = &c->vn[v->kids[k]];
                if (ch->type != VN_BONE) continue;
                ch->edit_t = qrot(inv, ch->edit_t);
                qmul(inv, ch->edit_r, tmp);
                qset(ch->edit_r, tmp);
            }
            local_rotation(c, id, GLTF_QX90);
        }
        for (int k = v->nkids - 1; k >= 0; k--) stack[top++] = v->kids[k];
    }
    // calc_bone_matrices (parents first: the depth-first order of the stack)
    top = 0;
    stack[top++] = VN_ROOT_ID;
    while (top > 0) {
        int id = stack[--top];
        VNode* v = &c->vn[id];
        if (v->type == VN_BONE) {
            bool pb = v->parent >= 0 && c->vn[v->parent].type == VN_BONE;
            mat4 pbind = pb ? c->vn[v->parent].bind_arma : mat4_identity();
            mat4 pedit = pb ? c->vn[v->parent].edit_arma : mat4_identity();
            v->bind_arma = mat4_mul(pbind, tr_matrix(v->bind_t, v->bind_r));
            v->edit_arma = mat4_mul(pedit, tr_matrix(v->edit_t, v->edit_r));
        }
        for (int k = v->nkids - 1; k >= 0; k--) stack[top++] = v->kids[k];
    }
    free(stack);
    return true;
}

// --- Images and materials -------------------------------------------------------------------

static bool file_exists(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    fclose(f);
    return true;
}

static bool same_file_bytes(const char* path, const uint8_t* data, size_t len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return false;
    bool same = true;
    uint8_t buf[65536];
    size_t at = 0, n;
    while (same && (n = fread(buf, 1, sizeof buf, f)) > 0) {
        if (at + n > len || memcmp(buf, data + at, n) != 0) same = false;
        at += n;
    }
    fclose(f);
    return same && at == len;
}

static const char* image_ext(const char* mime, const uint8_t* p, size_t n) {
    if (n >= 8 && memcmp(p, "\x89PNG", 4) == 0) return "png";
    if (n >= 3 && p[0] == 0xFF && p[1] == 0xD8) return "jpg";
    if (n >= 12 && memcmp(p, "RIFF", 4) == 0 && memcmp(p + 8, "WEBP", 4) == 0) return "webp";
    if (n >= 12 && memcmp(p, "\xABKTX 20", 7) == 0) return "ktx2";
    if (mime && strstr(mime, "png")) return "png";
    if (mime && strstr(mime, "jpeg")) return "jpg";
    if (mime && strstr(mime, "webp")) return "webp";
    return "bin";
}

static bool ensure_image_dir(Imp* c) {
    if (c->image_dir_state) return c->image_dir_state == 1;
    c->image_dir_state = 2;
    char stem[256];
    const char* base = c->d->path;
    for (const char* p = c->d->path; *p; p++)
        if (*p == '/' || *p == '\\') base = p + 1;
    snprintf(stem, sizeof stem, "%s", base[0] ? base : "gltf");
    char* dot = strrchr(stem, '.');
    if (dot && dot != stem) *dot = '\0';
    if (c->image_dir_opt) {
        snprintf(c->image_dir, sizeof c->image_dir, "%s", c->image_dir_opt);
        if (gltf_make_dir(c->image_dir)) c->image_dir_state = 1;
        return c->image_dir_state == 1;
    }
    snprintf(c->image_dir, sizeof c->image_dir, "%s/%s_textures", c->d->dir, stem);
    if (gltf_make_dir(c->image_dir)) {
        c->image_dir_state = 1;
        return true;
    }
    char cfg[900];
    if (tl_config_dir(cfg, sizeof cfg)) {
        char tex[1000];
        snprintf(tex, sizeof tex, "%s/textures", cfg);
        gltf_make_dir(tex);
        snprintf(c->image_dir, sizeof c->image_dir, "%s/%s", tex, stem);
        if (gltf_make_dir(c->image_dir)) c->image_dir_state = 1;
    }
    return c->image_dir_state == 1;
}

// The file of a glTF image: its path, or the embedded bytes written to the image folder ("" when unusable).
static const char* image_path(Imp* c, int image) {
    if (image < 0 || image >= (int)json_len(c->d->images)) return "";
    if (c->img_state[image]) return c->img_path[image];
    c->img_state[image] = 2;
    char* out = c->img_path[image];
    out[0] = '\0';
    const JsonValue* im = json_at(c->d->images, (size_t)image);
    const char* uri = json_get_str(im, "uri", NULL);
    const char* mime = json_get_str(im, "mimeType", NULL);
    if (uri && strncmp(uri, "data:", 5) != 0) {
        char rel[1024];
        gltf_uri_decode(uri, rel, sizeof rel);
        io_resolve_path(c->d->dir, rel, out, TL_IMAGE_PATH_LEN);
        const char* ext = strrchr(out, '.');
        if (ext && (strcmp(ext, ".webp") == 0 || strcmp(ext, ".ktx2") == 0)) c->unsupported_images++;
        else if (!file_exists(out)) c->missing_images++;
        c->img_state[image] = 1;
        return out;
    }
    uint8_t* owned = NULL;
    const uint8_t* bytes = NULL;
    size_t len = 0;
    if (uri) {
        const char* comma = strchr(uri, ',');
        if (comma && strstr(uri, ";base64")) bytes = owned = gltf_base64_decode(comma + 1, strlen(comma + 1), &len);
        if (!mime && strncmp(uri, "data:image/", 11) == 0) mime = uri + 5;
    } else {
        bytes = gltf_view_bytes(c->d, json_get_int(im, "bufferView", -1), &len);
    }
    if (!bytes || !len || !ensure_image_dir(c)) {
        free(owned);
        c->missing_images++;
        return out;
    }
    const char* ext = image_ext(mime, bytes, len);
    if (strcmp(ext, "png") != 0 && strcmp(ext, "jpg") != 0) c->unsupported_images++;
    // A file name from the image's name (characters a path can't hold replaced), else Image_<n>
    char name[128];
    const char* nm = json_get_str(im, "name", "");
    snprintf(name, sizeof name, "%.100s", nm[0] ? nm : "");
    if (!name[0]) snprintf(name, sizeof name, "Image_%d", image);
    for (char* p = name; *p; p++)
        if (strchr("<>:\"/\\|?*", *p) || (unsigned char)*p < 32) *p = '_';
    char* dot = strrchr(name, '.');
    if (dot && (strcmp(dot, ".png") == 0 || strcmp(dot, ".jpg") == 0 || strcmp(dot, ".jpeg") == 0)) *dot = '\0';
    for (int n = 0; n < 1000; n++) {
        if (n == 0) snprintf(out, TL_IMAGE_PATH_LEN, "%s/%s.%s", c->image_dir, name, ext);
        else snprintf(out, TL_IMAGE_PATH_LEN, "%s/%s.%03d.%s", c->image_dir, name, n, ext);
        if (!file_exists(out)) {
            if (!gltf_write_file(out, bytes, len, NULL, 0)) {
                out[0] = '\0';
                c->missing_images++;
                free(owned);
                return out;
            }
            break;
        }
        if (same_file_bytes(out, bytes, len)) break; // extracted before (the same file imported again)
    }
    c->extracted_images++;
    c->img_state[image] = 1;
    free(owned);
    image_cache_reload(out); // a previous import may have left another image in the cache under this name
    return out;
}

// A texture info (baseColorTexture...) into an IoTexture; false when it has no usable image.
static bool texture_info(Imp* c, const JsonValue* info, IoTexture* t, int channel, bool non_color) {
    if (!info) return false;
    io_texture_default(t);
    const JsonValue* tex = gltf_item(c->d->textures, json_get_int(info, "index", -1));
    if (!tex) return false;
    int src = json_get_int(tex, "source", -1);
    const JsonValue* ext = json_get(tex, "extensions");
    if (src < 0) { // EXT_texture_webp / KHR_texture_basisu without a fallback
        const JsonValue* alt = json_get(ext, "EXT_texture_webp");
        if (!alt) alt = json_get(ext, "KHR_texture_basisu");
        src = json_get_int(alt, "source", -1);
    }
    const char* path = image_path(c, src);
    if (!path[0]) return false;
    snprintf(t->path, sizeof t->path, "%s", path);
    t->channel = channel;
    t->non_color = non_color;
    const JsonValue* smp = gltf_item(c->d->samplers, json_get_int(tex, "sampler", -1));
    t->closest = json_get_int(smp, "magFilter", GLTF_LINEAR) == GLTF_NEAREST;
    int wrap = json_get_int(smp, "wrapS", GLTF_REPEAT);
    t->extension = wrap == GLTF_CLAMP_TO_EDGE ? IMAGE_EXT_EXTEND : wrap == GLTF_MIRRORED_REPEAT ? IMAGE_EXT_MIRROR : IMAGE_EXT_REPEAT;
    int texcoord = json_get_int(info, "texCoord", 0);
    const JsonValue* tt = json_get(json_get(info, "extensions"), "KHR_texture_transform");
    if (tt) {
        // Blender's texture_transform_gltf_to_blender: the Mapping node in Blender's UV space (v flipped)
        float off[2] = { 0, 0 }, sc[2] = { 1, 1 };
        json_get_floats(tt, "offset", off, 2);
        json_get_floats(tt, "scale", sc, 2);
        float rot = (float)json_get_num(tt, "rotation", 0);
        t->offset[0] = off[0] + sc[1] * sinf(rot);
        t->offset[1] = 1.0f - off[1] - sc[1] * cosf(rot);
        t->rotation = rot;
        t->scale[0] = sc[0];
        t->scale[1] = sc[1];
        texcoord = json_get_int(tt, "texCoord", texcoord);
    }
    if (texcoord != 0) c->other_texcoord++;
    return true;
}

static int sock_in(int type, const char* name) {
    const NodeDef* d = node_def(type);
    if (d)
        for (int i = 0; i < d->nin; i++)
            if (strcmp(d->in[i].name, name) == 0) return i;
    return -1;
}

static int sock_out(int type, const char* name) {
    const NodeDef* d = node_def(type);
    if (d)
        for (int i = 0; i < d->nout; i++)
            if (strcmp(d->out[i].name, name) == 0) return i;
    return -1;
}

// Inserts a Multiply between whatever feeds input `in` of node `to` and the input (Blender's "Color Factor" Mix node
// for colors, a Math node for values). value: the factor. Returns the new node (-1 when nothing is linked / full).
static int insert_multiply(NodeTree* t, int to, int in, const float* value, bool color, const char* label) {
    int l = nodetree_input_link(t, to, in);
    if (l < 0) return -1;
    NodeLink lk = t->links[l];
    const Node* tn = &t->nodes[to];
    int n = nodetree_add_node(t, color ? NODE_MIX : NODE_MATH, tn->x - 180.0f, tn->y + 40.0f * (float)in);
    if (n < 0) return -1;
    Node* m = &t->nodes[n];
    snprintf(m->label, NODE_LABEL_LEN, "%s", label);
    if (color) {
        m->prop[0] = MIX_DATA_COLOR;
        m->prop[1] = BLEND_MUL;
        m->in[sock_in(NODE_MIX, "Factor")][0] = 1.0f;
        int b = sock_in(NODE_MIX, "B_Color");
        m->in[b][0] = value[0];
        m->in[b][1] = value[1];
        m->in[b][2] = value[2];
        m->in[b][3] = 1.0f;
        nodetree_unlink_input(t, to, in);
        nodetree_link(t, lk.from, lk.from_sock, n, sock_in(NODE_MIX, "A_Color"));
        nodetree_link(t, n, sock_out(NODE_MIX, "Result_Color"), to, in);
    } else {
        m->prop[0] = MATH_MULTIPLY;
        m->in[1][0] = value[0];
        nodetree_unlink_input(t, to, in);
        nodetree_link(t, lk.from, lk.from_sock, n, 0);
        nodetree_link(t, n, 0, to, in);
    }
    return n;
}

static float fmax3(const float* v) { return fmaxf(v[0], fmaxf(v[1], v[2])); }

static int make_material(Imp* c, int index) {
    if (index < 0 || index >= (int)json_len(c->d->materials)) return -1;
    if (c->mat_of[index] != -2) return c->mat_of[index];
    c->mat_of[index] = -1;
    const JsonValue* m = json_at(c->d->materials, (size_t)index);
    const JsonValue* pbr = json_get(m, "pbrMetallicRoughness");
    const JsonValue* ext = json_get(m, "extensions");
    IoPbr p;
    io_pbr_default(&p);
    const char* nm = json_get_str(m, "name", "");
    if (nm[0]) snprintf(p.name, sizeof p.name, "%s", nm);
    else snprintf(p.name, sizeof p.name, "Material_%d", index);
    const JsonValue* sg = json_get(ext, "KHR_materials_pbrSpecularGlossiness");
    if (sg) c->specgloss++;
    if (json_get(ext, "KHR_materials_unlit")) c->unlit++;
    if (json_get(ext, "KHR_materials_volume")) c->volume++;
    // Base color and alpha (Blender's base_color())
    float bc[4] = { 1, 1, 1, 1 };
    json_get_floats(sg ? sg : pbr, sg ? "diffuseFactor" : "baseColorFactor", bc, 4);
    const char* mode = json_get_str(m, "alphaMode", "OPAQUE");
    float cutoff = (float)json_get_num(m, "alphaCutoff", 0.5);
    bool has_bct = texture_info(c, json_get(sg ? sg : pbr, sg ? "diffuseTexture" : "baseColorTexture"), &p.base_color_tex, -1, false);
    memcpy(p.base_color, bc, 3 * sizeof(float));
    p.base_color[3] = 1.0f;
    bool blend = strcmp(mode, "BLEND") == 0, mask = strcmp(mode, "MASK") == 0;
    p.alpha_blend = blend;
    p.alpha_cutoff = mask ? cutoff : 0.0f;
    float alpha = bc[3];
    if (!has_bct) {
        p.alpha = !blend && !mask ? 1.0f : mask ? (alpha >= cutoff ? 1.0f : 0.0f) : alpha;
    } else {
        p.alpha = 1.0f;
        if (blend || mask) {
            p.alpha_tex = p.base_color_tex;
            p.alpha_tex.channel = 3;
        }
    }
    // Metallic / roughness: G = roughness, B = metallic of one texture
    float metal = (float)json_get_num(pbr, "metallicFactor", 1.0), rough = (float)json_get_num(pbr, "roughnessFactor", 1.0);
    if (sg) {
        metal = 0.0f;
        rough = 1.0f - (float)json_get_num(sg, "glossinessFactor", 1.0);
    }
    bool has_mr = !sg && texture_info(c, json_get(pbr, "metallicRoughnessTexture"), &p.metallic_tex, 2, true);
    if (has_mr) {
        p.roughness_tex = p.metallic_tex;
        p.roughness_tex.channel = 1;
    }
    p.metallic = has_mr ? 1.0f : metal;
    p.roughness = has_mr ? 1.0f : rough;
    // Normal map (Image Texture -> Normal Map with the scale as its strength)
    if (texture_info(c, json_get(m, "normalTexture"), &p.normal_tex, -1, true))
        p.normal_strength = (float)json_get_num(json_get(m, "normalTexture"), "scale", 1.0);
    if (json_get(m, "occlusionTexture")) c->occlusion++;
    // Emission (Blender's emission(): a gray factor goes into the strength)
    float ef[3] = { 0, 0, 0 };
    json_get_floats(m, "emissiveFactor", ef, 3);
    float strength = (float)json_get_num(json_get(ext, "KHR_materials_emissive_strength"), "emissiveStrength", 1.0);
    if (ef[0] == ef[1] && ef[1] == ef[2]) {
        strength *= ef[0];
        ef[0] = ef[1] = ef[2] = 1.0f;
    }
    bool has_et = texture_info(c, json_get(m, "emissiveTexture"), &p.emission_tex, -1, false);
    memcpy(p.emission_color, ef, sizeof ef);
    if (has_et) p.emission_color[0] = p.emission_color[1] = p.emission_color[2] = 1.0f;
    p.emission_strength = strength;
    // Extensions
    const JsonValue* tr = json_get(ext, "KHR_materials_transmission");
    float trans = (float)json_get_num(tr, "transmissionFactor", 0.0);
    bool has_tt = texture_info(c, json_get(tr, "transmissionTexture"), &p.transmission_tex, 0, true);
    p.transmission = has_tt ? 1.0f : trans;
    p.ior = (float)json_get_num(json_get(ext, "KHR_materials_ior"), "ior", 1.5);
    const JsonValue* cc = json_get(ext, "KHR_materials_clearcoat");
    if (cc) {
        p.coat = (float)json_get_num(cc, "clearcoatFactor", 0.0);
        p.coat_roughness = (float)json_get_num(cc, "clearcoatRoughnessFactor", json_get(cc, "clearcoatRoughnessTexture") ? 0.0 : 0.03);
        if (json_get(cc, "clearcoatTexture") || json_get(cc, "clearcoatRoughnessTexture")) c->texture_factor_lost++;
    }
    const JsonValue* sh = json_get(ext, "KHR_materials_sheen");
    if (sh) {
        p.sheen = 1.0f;
        p.sheen_tint[0] = p.sheen_tint[1] = p.sheen_tint[2] = 0.0f;
        json_get_floats(sh, "sheenColorFactor", p.sheen_tint, 3);
        p.sheen_roughness = (float)json_get_num(sh, "sheenRoughnessFactor", 0.0);
        if (json_get(sh, "sheenColorTexture") || json_get(sh, "sheenRoughnessTexture")) c->sheen_tex++;
    }
    const JsonValue* sp = json_get(ext, "KHR_materials_specular");
    if (sp) {
        p.specular_ior_level = 0.5f * (float)json_get_num(sp, "specularFactor", 1.0);
        json_get_floats(sp, "specularColorFactor", p.specular_tint, 3);
        if (json_get(sp, "specularTexture") || json_get(sp, "specularColorTexture")) c->spec_tex++;
    }
    p.double_sided = json_get_bool(m, "doubleSided", false);
    int mi = io_material_from_pbr(c->s, &p);
    if (mi < 0) return -1;
    c->mat_of[index] = mi;
    // The factors of textured inputs: Multiply nodes between the texture and the input, as Blender builds them
    NodeTree* t = c->s->materials[mi].tree;
    int bsdf = t ? nodetree_surface_principled(t) : -1;
    if (bsdf >= 0) {
        int in_bc = sock_in(NODE_BSDF_PRINCIPLED, "Base Color"), in_a = sock_in(NODE_BSDF_PRINCIPLED, "Alpha");
        if (has_bct && (bc[0] != 1.0f || bc[1] != 1.0f || bc[2] != 1.0f)) insert_multiply(t, bsdf, in_bc, bc, true, "Color Factor");
        if (has_bct && (blend || mask) && alpha != 1.0f) insert_multiply(t, bsdf, in_a, &alpha, false, "Alpha Factor");
        if (has_bct && mask) { // Blender's alpha clip: 1 - (alpha < cutoff)
            float one = 1.0f;
            int lt = insert_multiply(t, bsdf, in_a, &cutoff, false, "Alpha Clip");
            if (lt >= 0) {
                t->nodes[lt].prop[0] = MATH_LESS_THAN;
                int sub = insert_multiply(t, bsdf, in_a, &one, false, "Alpha Clip");
                if (sub >= 0) { // the clip reads 1 - x: x goes to the second input
                    Node* sn = &t->nodes[sub];
                    sn->prop[0] = MATH_SUBTRACT;
                    int l = nodetree_input_link(t, sub, 0);
                    if (l >= 0) {
                        NodeLink lk = t->links[l];
                        nodetree_unlink_input(t, sub, 0);
                        sn->in[0][0] = 1.0f;
                        nodetree_link(t, lk.from, lk.from_sock, sub, 1);
                    }
                }
            }
        }
        if (has_mr && metal != 1.0f) insert_multiply(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Metallic"), &metal, false, "Metallic Factor");
        if (has_mr && rough != 1.0f) insert_multiply(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Roughness"), &rough, false, "Roughness Factor");
        if (has_et && fmax3(ef) >= 0.0f && (ef[0] != 1.0f || ef[1] != 1.0f || ef[2] != 1.0f))
            insert_multiply(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Emission Color"), ef, true, "Emissive Factor");
        if (has_tt && trans != 1.0f) insert_multiply(t, bsdf, sock_in(NODE_BSDF_PRINCIPLED, "Transmission Weight"), &trans, false, "Transmission Factor");
    }
    return mi;
}

// --- Meshes ---------------------------------------------------------------------------------

typedef struct Prim {
    float* pos;
    float* nrm;
    float* uv;
    uint32_t* joints[4];
    float* weights[4];
    int vcount;
} Prim;

typedef struct MergeKey {
    float v[3 + 3 + 32]; // position, normal, joints/weights of up to 4 sets (as floats)
} MergeKey;

static uint64_t hash_bytes(const void* p, size_t n) {
    const uint8_t* b = p;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; i++) h = (h ^ b[i]) * 1099511628211ull;
    return h;
}

// Builds the Tlender mesh of a glTF mesh (one per mesh and skin, as Blender's cache). Returns its MeshMade index.
static int make_mesh(Imp* c, int gmesh, int skin) {
    for (int i = 0; i < c->nmade; i++)
        if (c->made[i].gmesh == gmesh && c->made[i].skin == skin) return i;
    const JsonValue* me = gltf_item(c->d->meshes, gmesh);
    const JsonValue* prims = json_get(me, "primitives");
    int np = (int)json_len(prims);
    bool has_normals = false;
    int sets = 0;
    int ntargets = 0; // morph targets (shape keys)
    for (int pi = 0; pi < np; pi++) {
        const JsonValue* at = json_get(json_at(prims, (size_t)pi), "attributes");
        if (json_get_int(at, "POSITION", -1) < 0) continue;
        if (json_get(at, "NORMAL") && c->opt->smooth_from_normals) has_normals = true;
        if (skin >= 0) {
            int k = 0;
            char jn[16], wn[16];
            for (;; k++) {
                snprintf(jn, sizeof jn, "JOINTS_%d", k);
                snprintf(wn, sizeof wn, "WEIGHTS_%d", k);
                if (!json_get(at, jn) || !json_get(at, wn)) break;
            }
            if (k > sets) sets = k;
        }
        if (json_get(at, "TEXCOORD_1")) c->extra_uvs++;
        if (json_get(at, "COLOR_0")) c->vcolor_prims++;
        int nt_ = (int)json_len(json_get(json_at(prims, (size_t)pi), "targets"));
        if (nt_ > ntargets) ntargets = nt_;
    }
    if (sets > 4) sets = 4;
    if (ntargets > 1000) ntargets = 1000;
    if (ntargets) c->morph_meshes++;
    float* vdel = NULL; // morph targets: ntargets offsets per vertex (glTF axes)
    // Gathered vertices (glTF axes until the end) and corners
    float* vpos = NULL;
    float* vnrm = NULL;
    uint32_t* vj = NULL;  // sets * 4 per vertex
    float* vw = NULL;
    uint32_t nv = 0, capv = 0;
    uint32_t* corners = NULL; // 3 per triangle
    float* cuv = NULL;        // 2 per corner
    uint16_t* tmat = NULL;    // slot per triangle
    bool* tnormal = NULL;     // the triangle's primitive has normals
    uint32_t nt = 0, capt = 0;
    int slots[TL_MAX_SLOTS], nslots = 0, empty_slot = -1;
    bool has_materials = false; // no primitive with a material: no slots at all (Blender)
    for (int pi = 0; pi < np; pi++) {
        const JsonValue* pr = json_at(prims, (size_t)pi);
        has_materials |= json_get_int(pr, "material", -1) >= 0 || json_get(json_get(pr, "attributes"), "COLOR_0") != NULL;
    }
    bool ok = true;
    for (int pi = 0; pi < np && ok; pi++) {
        const JsonValue* pr = json_at(prims, (size_t)pi);
        const JsonValue* at = json_get(pr, "attributes");
        int pa = json_get_int(at, "POSITION", -1);
        if (pa < 0) continue;
        if (json_get(json_get(pr, "extensions"), "KHR_draco_mesh_compression")) {
            c->skipped_prims++;
            continue;
        }
        int mode = json_get_int(pr, "mode", 4);
        if (mode < 4 || mode > 6) {
            c->skipped_prims++;
            continue;
        }
        int pc, pcomps;
        float* pos = gltf_read_floats(c->d, pa, &pc, &pcomps);
        if (!pos || pcomps != 3) {
            free(pos);
            c->skipped_prims++;
            continue;
        }
        uint32_t* idx = NULL;
        int ni = pc, icomps = 1;
        int ia = json_get_int(pr, "indices", -1);
        if (ia >= 0) idx = gltf_read_uints(c->d, ia, &ni, &icomps);
        else {
            idx = malloc(sizeof(uint32_t) * ((size_t)pc + 1));
            if (idx)
                for (int i = 0; i < pc; i++) idx[i] = (uint32_t)i;
        }
        if (!idx || icomps != 1) {
            free(pos);
            free(idx);
            c->skipped_prims++;
            continue;
        }
        // Triangles
        uint32_t ntri = mode == 4 ? (uint32_t)ni / 3 : ni >= 3 ? (uint32_t)ni - 2 : 0;
        uint32_t* tri = malloc(sizeof(uint32_t) * 3 * ((size_t)ntri + 1));
        if (!tri) {
            free(pos);
            free(idx);
            ok = false;
            break;
        }
        uint32_t w = 0;
        for (uint32_t t = 0; t < ntri; t++) {
            uint32_t a, b, cc;
            if (mode == 4) a = idx[3 * t], b = idx[3 * t + 1], cc = idx[3 * t + 2];
            else if (mode == 5) {
                if (t & 1) a = idx[t], b = idx[t + 2], cc = idx[t + 1];
                else a = idx[t], b = idx[t + 1], cc = idx[t + 2];
            } else a = idx[0], b = idx[t + 1], cc = idx[t + 2];
            if (a >= (uint32_t)pc || b >= (uint32_t)pc || cc >= (uint32_t)pc) continue;
            tri[w * 3] = a;
            tri[w * 3 + 1] = b;
            tri[w * 3 + 2] = cc;
            w++;
        }
        ntri = w;
        // The vertices the primitive uses, in index order (np.unique)
        uint32_t* remap = malloc(sizeof(uint32_t) * ((size_t)pc + 1));
        if (!remap) {
            free(pos);
            free(idx);
            free(tri);
            ok = false;
            break;
        }
        for (int i = 0; i < pc; i++) remap[i] = UINT32_MAX;
        for (uint32_t k = 0; k < ntri * 3; k++) remap[tri[k]] = 0;
        uint32_t used = 0;
        for (int i = 0; i < pc; i++)
            if (remap[i] == 0) remap[i] = used++;
        c->loose_verts += pc - (int)used;
        // Attributes
        int count, comps;
        float* nrm = NULL;
        float* uv = NULL;
        if (has_normals) {
            int na = json_get_int(at, "NORMAL", -1);
            nrm = na >= 0 ? gltf_read_floats(c->d, na, &count, &comps) : NULL;
            if (nrm && (count != pc || comps != 3)) {
                free(nrm);
                nrm = NULL;
            }
        }
        int ua = json_get_int(at, "TEXCOORD_0", -1);
        if (ua >= 0) {
            uv = gltf_read_floats(c->d, ua, &count, &comps);
            if (uv && (count != pc || comps != 2)) {
                free(uv);
                uv = NULL;
            }
        }
        uint32_t* js[4] = { NULL };
        float* ws[4] = { NULL };
        for (int k = 0; k < sets; k++) {
            char jn[16], wn[16];
            snprintf(jn, sizeof jn, "JOINTS_%d", k);
            snprintf(wn, sizeof wn, "WEIGHTS_%d", k);
            int jc, jcomps, wc, wcomps;
            js[k] = json_get(at, jn) ? gltf_read_uints(c->d, json_get_int(at, jn, -1), &jc, &jcomps) : NULL;
            ws[k] = json_get(at, wn) ? gltf_read_floats(c->d, json_get_int(at, wn, -1), &wc, &wcomps) : NULL;
            if (js[k] && (jc != pc || jcomps != 4)) free(js[k]), js[k] = NULL;
            if (ws[k] && (wc != pc || wcomps != 4)) free(ws[k]), ws[k] = NULL;
        }
        float** tp = ntargets ? calloc((size_t)ntargets, sizeof *tp) : NULL;
        const JsonValue* tgs = json_get(pr, "targets");
        for (int t = 0; tp && t < ntargets && t < (int)json_len(tgs); t++) {
            int ta = json_get_int(json_at(tgs, (size_t)t), "POSITION", -1);
            int tc = 0, tcomps = 0;
            tp[t] = ta >= 0 ? gltf_read_floats(c->d, ta, &tc, &tcomps) : NULL;
            if (tp[t] && (tc != pc || tcomps != 3)) free(tp[t]), tp[t] = NULL;
        }
        // Material slot (Blender merges the slots of the same material)
        int gm = json_get_int(pr, "material", -1);
        int mat = c->opt->materials ? make_material(c, gm) : -1;
        int slot = has_materials ? -1 : 0;
        if (!has_materials) {
        } else if (mat >= 0) {
            for (int k = 0; k < nslots; k++)
                if (slots[k] == mat) slot = k;
        } else if (empty_slot >= 0) {
            slot = empty_slot;
        }
        if (slot < 0) {
            if (nslots < TL_MAX_SLOTS) {
                slot = nslots;
                slots[nslots++] = mat;
                if (mat < 0) empty_slot = slot;
            } else {
                slot = TL_MAX_SLOTS - 1;
                c->too_many_slots++;
            }
        }
        // Append
        uint32_t base = nv;
        if (nv + used > capv) {
            uint32_t nc = capv ? capv : 1024;
            while (nc < nv + used) nc *= 2;
            float* np_ = realloc(vpos, sizeof(float) * 3 * nc);
            if (np_) vpos = np_;
            float* nn_ = has_normals ? realloc(vnrm, sizeof(float) * 3 * nc) : vnrm;
            if (nn_) vnrm = nn_;
            uint32_t* nj = sets ? realloc(vj, sizeof(uint32_t) * 4 * (size_t)sets * nc) : vj;
            if (nj) vj = nj;
            float* nw = sets ? realloc(vw, sizeof(float) * 4 * (size_t)sets * nc) : vw;
            if (nw) vw = nw;
            float* nd = ntargets ? realloc(vdel, sizeof(float) * 3 * (size_t)ntargets * nc) : vdel;
            if (nd) vdel = nd;
            if (ntargets && !nd) ok = false;
            if (!np_ || (has_normals && !nn_) || (sets && (!nj || !nw))) ok = false;
            capv = nc;
        }
        if (nt + ntri > capt) {
            uint32_t nc = capt ? capt : 1024;
            while (nc < nt + ntri) nc *= 2;
            uint32_t* a = realloc(corners, sizeof(uint32_t) * 3 * nc);
            if (a) corners = a;
            float* b = realloc(cuv, sizeof(float) * 6 * nc);
            if (b) cuv = b;
            uint16_t* m = realloc(tmat, sizeof(uint16_t) * nc);
            if (m) tmat = m;
            bool* hn = realloc(tnormal, sizeof(bool) * nc);
            if (hn) tnormal = hn;
            if (!a || !b || !m || !hn) ok = false;
            capt = nc;
        }
        if (ok) {
            for (int i = 0; i < pc; i++) {
                uint32_t r = remap[i];
                if (r == UINT32_MAX) continue;
                uint32_t vi = base + r;
                memcpy(vpos + 3 * vi, pos + 3 * i, 3 * sizeof(float));
                for (int t = 0; t < ntargets; t++)
                    for (int a = 0; a < 3; a++)
                        vdel[((size_t)vi * (size_t)ntargets + (size_t)t) * 3 + (size_t)a] = tp && tp[t] ? tp[t][3 * i + a] : 0.0f;
                if (has_normals) {
                    if (nrm) memcpy(vnrm + 3 * vi, nrm + 3 * i, 3 * sizeof(float));
                    else memset(vnrm + 3 * vi, 0, 3 * sizeof(float));
                }
                for (int k = 0; k < sets; k++) {
                    for (int q = 0; q < 4; q++) {
                        vj[((size_t)vi * (size_t)sets + (size_t)k) * 4 + (size_t)q] = js[k] ? js[k][4 * i + q] : 0;
                        vw[((size_t)vi * (size_t)sets + (size_t)k) * 4 + (size_t)q] = ws[k] ? ws[k][4 * i + q] : 0.0f;
                    }
                }
            }
            for (uint32_t t = 0; t < ntri; t++) {
                for (int k = 0; k < 3; k++) {
                    uint32_t src = tri[t * 3 + k];
                    corners[(nt + t) * 3 + k] = base + remap[src];
                    cuv[((nt + t) * 3 + k) * 2] = uv ? uv[2 * src] : 0.0f;
                    cuv[((nt + t) * 3 + k) * 2 + 1] = uv ? 1.0f - uv[2 * src + 1] : 0.0f; // Blender's v flip
                }
                tmat[nt + t] = (uint16_t)slot;
                tnormal[nt + t] = nrm != NULL;
            }
            nv += used;
            nt += ntri;
        }
        free(pos);
        free(idx);
        free(tri);
        free(remap);
        free(nrm);
        free(uv);
        for (int t = 0; tp && t < ntargets; t++) free(tp[t]);
        free(tp);
        for (int k = 0; k < 4; k++) {
            free(js[k]);
            free(ws[k]);
        }
    }
    // Merge Vertices (off by default): the same position, normal (to 1/50000) and weights
    if (ok && c->opt->merge_vertices && nv && !ntargets) { // (with morph targets the vertices stay apart)
        uint32_t* map = malloc(sizeof(uint32_t) * nv);
        uint32_t hcap = 1;
        while (hcap < nv * 2) hcap <<= 1;
        uint32_t* table = malloc(sizeof(uint32_t) * hcap);
        if (map && table) {
            for (uint32_t i = 0; i < hcap; i++) table[i] = UINT32_MAX;
            uint32_t keep = 0;
            int klen = 3 + (has_normals ? 3 : 0) + sets * 8;
            MergeKey* keys = malloc(sizeof(MergeKey) * nv);
            if (keys) {
                for (uint32_t i = 0; i < nv; i++) {
                    MergeKey* k = &keys[i];
                    memset(k, 0, sizeof *k);
                    int q = 0;
                    for (int a = 0; a < 3; a++) k->v[q++] = vpos[3 * i + a];
                    if (has_normals)
                        for (int a = 0; a < 3; a++) k->v[q++] = truncf(vnrm[3 * i + a] * 50000.0f) * (1.0f / 50000.0f);
                    for (int s = 0; s < sets; s++)
                        for (int a = 0; a < 4; a++) {
                            k->v[q++] = (float)vj[((size_t)i * (size_t)sets + (size_t)s) * 4 + (size_t)a];
                            k->v[q++] = vw[((size_t)i * (size_t)sets + (size_t)s) * 4 + (size_t)a];
                        }
                    for (int a = 0; a < q; a++)
                        if (k->v[a] == 0.0f) k->v[a] = 0.0f; // -0 == 0
                    uint32_t h = (uint32_t)hash_bytes(k->v, sizeof(float) * (size_t)klen) & (hcap - 1);
                    for (;;) {
                        uint32_t e = table[h];
                        if (e == UINT32_MAX) {
                            table[h] = i;
                            map[i] = keep;
                            // move vertex i to slot keep
                            if (keep != i) {
                                memcpy(vpos + 3 * keep, vpos + 3 * i, 3 * sizeof(float));
                                if (has_normals) {
                                    for (int a = 0; a < 3; a++) vnrm[3 * keep + a] = k->v[3 + a];
                                }
                                if (sets) {
                                    memmove(vj + (size_t)keep * (size_t)sets * 4, vj + (size_t)i * (size_t)sets * 4, sizeof(uint32_t) * (size_t)sets * 4);
                                    memmove(vw + (size_t)keep * (size_t)sets * 4, vw + (size_t)i * (size_t)sets * 4, sizeof(float) * (size_t)sets * 4);
                                }
                            } else if (has_normals) {
                                for (int a = 0; a < 3; a++) vnrm[3 * keep + a] = k->v[3 + a];
                            }
                            keep++;
                            break;
                        }
                        if (memcmp(keys[e].v, k->v, sizeof(float) * (size_t)klen) == 0) {
                            map[i] = map[e];
                            break;
                        }
                        h = (h + 1) & (hcap - 1);
                    }
                }
                for (uint32_t t = 0; t < nt * 3; t++) corners[t] = map[corners[t]];
                nv = keep;
                free(keys);
            }
        }
        free(map);
        free(table);
    }
    // Morph targets as absolute positions (vertex + offset), converted and skinned like the vertices
    float* kpos = ok && ntargets ? malloc(sizeof(float) * 3 * (size_t)ntargets * (nv ? nv : 1)) : NULL;
    if (ntargets && !kpos) ok = false;
    for (uint32_t i = 0; kpos && i < nv; i++)
        for (int t = 0; t < ntargets; t++)
            for (int a = 0; a < 3; a++) {
                size_t q = ((size_t)i * (size_t)ntargets + (size_t)t) * 3 + (size_t)a;
                kpos[q] = vpos[3 * i + a] + vdel[q];
            }
    for (size_t q = 0; kpos && q < (size_t)nv * (size_t)ntargets; q++) {
        vec3 p = gltf_loc_in(kpos + 3 * q);
        kpos[3 * q] = p.x, kpos[3 * q + 1] = p.y, kpos[3 * q + 2] = p.z;
    }
    // To Tlender's axes; skinned into the bind pose (armature space)
    if (ok) {
        for (uint32_t i = 0; i < nv; i++) {
            vec3 p = gltf_loc_in(vpos + 3 * i);
            vpos[3 * i] = p.x, vpos[3 * i + 1] = p.y, vpos[3 * i + 2] = p.z;
            if (has_normals) {
                vec3 n = gltf_loc_in(vnrm + 3 * i);
                vnrm[3 * i] = n.x, vnrm[3 * i + 1] = n.y, vnrm[3 * i + 2] = n.z;
            }
        }
    }
    const JsonValue* sk = gltf_item(c->d->skins, skin);
    const JsonValue* joints = json_get(sk, "joints");
    int nj = (int)json_len(joints);
    if (ok && sets && nj) {
        mat4* jm = malloc(sizeof(mat4) * (size_t)nj);
        int count = 0, comps = 0;
        int iba = json_get_int(sk, "inverseBindMatrices", -1);
        float* ib = iba >= 0 ? gltf_read_floats(c->d, iba, &count, &comps) : NULL;
        if (jm) {
            for (int k = 0; k < nj; k++) {
                int g = json_int(json_at(joints, (size_t)k), -1);
                mat4 bind = g >= 0 && g < (int)json_len(c->d->nodes) ? c->vn[vn_of_node(g)].bind_arma : mat4_identity();
                mat4 inv = ib && comps == 16 && k < count ? gltf_matrix_in(ib + 16 * k) : mat4_identity();
                jm[k] = mat4_mul(bind, inv);
            }
            bool zero_warned = false;
            for (uint32_t i = 0; i < nv; i++) {
                float acc[16] = { 0 };
                float wsum = 0.0f;
                for (int s = 0; s < sets; s++)
                    for (int a = 0; a < 4; a++) {
                        size_t at = ((size_t)i * (size_t)sets + (size_t)s) * 4 + (size_t)a;
                        float wgt = vw[at];
                        uint32_t jt = vj[at];
                        if (wgt == 0.0f || jt >= (uint32_t)nj) continue;
                        for (int e = 0; e < 16; e++) acc[e] += wgt * jm[jt].m[e];
                        wsum += wgt;
                    }
                if (wsum == 0.0f) { // invalid file: Blender gives the vertex fully to the first joint of its first set
                    if (!zero_warned) zero_warned = true;
                    vw[(size_t)i * (size_t)sets * 4] = 1.0f;
                    uint32_t jt = vj[(size_t)i * (size_t)sets * 4];
                    if (jt < (uint32_t)nj) memcpy(acc, jm[jt].m, sizeof acc);
                    else {
                        mat4 id = mat4_identity();
                        memcpy(acc, id.m, sizeof acc);
                    }
                    wsum = 1.0f;
                }
                mat4 M;
                for (int e = 0; e < 16; e++) M.m[e] = acc[e] / wsum;
                vec3 p = mat4_mul_point(M, v3(vpos[3 * i], vpos[3 * i + 1], vpos[3 * i + 2]));
                vpos[3 * i] = p.x, vpos[3 * i + 1] = p.y, vpos[3 * i + 2] = p.z;
                for (int t = 0; kpos && t < ntargets; t++) {
                    float* kp = kpos + ((size_t)i * (size_t)ntargets + (size_t)t) * 3;
                    vec3 q = mat4_mul_point(M, v3(kp[0], kp[1], kp[2]));
                    kp[0] = q.x, kp[1] = q.y, kp[2] = q.z;
                }
                if (has_normals) {
                    vec3 n = v3_norm(mat4_mul_dir(M, v3(vnrm[3 * i], vnrm[3 * i + 1], vnrm[3 * i + 2])));
                    vnrm[3 * i] = n.x, vnrm[3 * i + 1] = n.y, vnrm[3 * i + 2] = n.z;
                }
            }
        }
        free(jm);
        free(ib);
    }
    int mi = -1;
    if (ok) {
        mi = scene_alloc_mesh(c->s);
        if (mi < 0) ok = false;
    }
    if (ok) {
        Mesh* m = &c->s->meshes[mi];
        m->refcount = 0;
        for (uint32_t i = 0; i < nv; i++) mesh_add_vert(m, v3(vpos[3 * i], vpos[3 * i + 1], vpos[3 * i + 2]));
        for (uint32_t t = 0; t < nt; t++) {
            const uint32_t* tv = corners + 3 * t;
            float uvs[3][2];
            for (int k = 0; k < 3; k++) {
                uvs[k][0] = cuv[(t * 3 + k) * 2];
                uvs[k][1] = cuv[(t * 3 + k) * 2 + 1];
            }
            mesh_add_face_uv(m, tv, (const float(*)[2])uvs, 3);
            m->face_mat[m->face_count - 1] = tmat[t];
            // Smooth unless every corner normal is the face normal (Blender's set_poly_smoothing)
            if (has_normals && tnormal[t]) {
                vec3 a = v3(vpos[3 * tv[0]], vpos[3 * tv[0] + 1], vpos[3 * tv[0] + 2]);
                vec3 b = v3(vpos[3 * tv[1]], vpos[3 * tv[1] + 1], vpos[3 * tv[1] + 2]);
                vec3 cc = v3(vpos[3 * tv[2]], vpos[3 * tv[2] + 1], vpos[3 * tv[2] + 2]);
                vec3 fn = v3_norm(v3_cross(v3_sub(b, a), v3_sub(cc, a)));
                bool sm = false;
                for (int k = 0; k < 3 && !sm; k++) {
                    vec3 n = v3(vnrm[3 * tv[k]], vnrm[3 * tv[k] + 1], vnrm[3 * tv[k] + 2]);
                    sm = v3_dot(n, fn) <= 0.9999999f;
                }
                m->fflag[m->face_count - 1] = sm ? MESH_FACE_SMOOTH : 0;
            }
        }
        // Vertex groups: one per joint with weights here, named after its bone (Blender makes one for every joint; Tlender's
        // groups are dense, so the unused ones of a big rig would only cost memory)
        if (sets && nj) {
            int* group = malloc(sizeof(int) * (size_t)nj);
            uint8_t* used = calloc((size_t)nj, 1);
            for (size_t q = 0; used && q < (size_t)nv * (size_t)sets * 4; q++)
                if (vw[q] != 0.0f && vj[q] < (uint32_t)nj) used[vj[q]] = 1;
            for (int k = 0; group && k < nj; k++) {
                group[k] = -1;
                if (used && !used[k]) continue;
                int g = json_int(json_at(joints, (size_t)k), -1);
                const VNode* bv = g >= 0 && g < (int)json_len(c->d->nodes) ? &c->vn[vn_of_node(g)] : NULL;
                const char* bname = "Bone";
                char tmp[TL_NAME_LEN];
                if (bv && bv->bone >= 0 && bv->bone_arma >= 0 && c->vn[bv->bone_arma].object >= 0) {
                    const Armature* a = &c->s->armatures[c->s->objects[c->vn[bv->bone_arma].object].armature];
                    bname = a->bones[bv->bone].name;
                } else if (bv) {
                    snprintf(tmp, sizeof tmp, "%s", bv->name ? bv->name : bv->default_name);
                    bname = tmp;
                }
                int gi = mesh_vgroup_find(m, bname);
                group[k] = gi >= 0 ? gi : mesh_vgroup_add(m, bname);
            }
            if (group) {
                for (uint32_t i = 0; i < nv; i++)
                    for (int s = 0; s < sets; s++)
                        for (int a = 0; a < 4; a++) {
                            size_t at = ((size_t)i * (size_t)sets + (size_t)s) * 4 + (size_t)a;
                            if (vw[at] != 0.0f && vj[at] < (uint32_t)nj && group[vj[at]] >= 0)
                                mesh_set_weight(m, group[vj[at]], i, vw[at]); // REPLACE, like Blender
                        }
                m->vgroup_active = 0;
                mesh_weights_changed(m);
            }
            free(group);
            free(used);
        }
        mesh_select_all(m, false);
        mesh_rebuild(m);
        mesh_uv_changed(m);
        c->rep->vertices += (int)m->vert_count;
        if (kpos && nv && shapekey_add(m, "Basis", false) >= 0) { // Blender: a key per target, named by extras.targetNames
            const JsonValue* names = json_get(json_get(me, "extras"), "targetNames");
            const JsonValue* wts = json_get(me, "weights");
            vec3* p = malloc(sizeof *p * nv);
            for (int t = 0; p && t < ntargets; t++) {
                char nm[TL_SHAPEKEY_NAME_LEN];
                const char* given = json_str(json_at(names, (size_t)t), NULL);
                if (given && given[0]) snprintf(nm, sizeof nm, "%s", given);
                else snprintf(nm, sizeof nm, "target_%d", t);
                int k = shapekey_add(m, nm, false);
                if (k < 0) break;
                for (uint32_t i = 0; i < nv; i++) {
                    const float* kp = kpos + ((size_t)i * (size_t)ntargets + (size_t)t) * 3;
                    p[i] = v3(kp[0], kp[1], kp[2]);
                }
                shapekey_set_positions(m, k, p);
                m->sk->keys[k].value = (float)json_num(json_at(wts, (size_t)t), 0.0);
            }
            free(p);
            m->sk->active = 0;
            c->shape_keys += ntargets;
            c->rep->shape_keys += ntargets;
        }
        c->rep->faces += (int)m->face_count;
    }
    free(vpos);
    free(vnrm);
    free(vj);
    free(vw);
    free(vdel);
    free(kpos);
    free(corners);
    free(cuv);
    free(tmat);
    free(tnormal);
    if (!ok) return -1;
    if (c->nmade == c->capmade) {
        int nc = c->capmade ? c->capmade * 2 : 16;
        MeshMade* n = realloc(c->made, sizeof *n * (size_t)nc);
        if (!n) return -1;
        c->made = n;
        c->capmade = nc;
    }
    MeshMade* mm = &c->made[c->nmade];
    memset(mm, 0, sizeof *mm);
    mm->gmesh = gmesh;
    mm->skin = skin;
    mm->mesh = mi;
    memcpy(mm->slots, slots, sizeof slots);
    mm->nslots = nslots;
    return c->nmade++;
}

// --- Objects ----------------------------------------------------------------------------------

static const char* vn_name(const VNode* v) { return v->name ? v->name : v->default_name; }

static Object* new_object(Imp* c, int type, const char* name) {
    Object* o = scene_new_object(c->s, (ObjectType)type, name && name[0] ? name : "Object", v3(0, 0, 0));
    if (!o) return NULL;
    o->selected = false;
    return o;
}

static float empty_display_size(const Imp* c, int id) {
    vec3 t;
    float r[4];
    vec3 s;
    vn_trs(&c->vn[id], &t, r, &s);
    float best = v3_len(t) * 0.4f;
    for (int k = 0; k < c->vn[id].nkids; k++) {
        vn_trs(&c->vn[c->vn[id].kids[k]], &t, r, &s);
        float x = v3_len(t) * 0.4f;
        if (x < best) best = x;
    }
    return fmaxf(best, 0.001f);
}

static void make_camera(Imp* c, Object* o, int gcam) {
    const JsonValue* cam = gltf_item(c->d->cameras, gcam);
    const char* type = json_get_str(cam, "type", "perspective");
    float aspect = c->dst && c->dst->render.res_y > 0 ? (float)c->dst->render.res_x / (float)c->dst->render.res_y : 16.0f / 9.0f;
    if (strcmp(type, "orthographic") == 0) { // Blender's importer: the scale is twice the larger magnification
        const JsonValue* oc = json_get(cam, "orthographic");
        float xm = (float)json_get_num(oc, "xmag", 1.0), ym = (float)json_get_num(oc, "ymag", 1.0);
        o->cam.type = CAM_ORTHO;
        o->cam.ortho_scale = 2.0f * fmaxf(fabsf(xm), fabsf(ym));
        if (!(o->cam.ortho_scale > 0.0f)) o->cam.ortho_scale = 6.0f;
        o->cam.clip_start = (float)json_get_num(oc, "znear", 0.1);
        o->cam.clip_end = (float)json_get_num(oc, "zfar", 1000.0);
        if (!(o->cam.clip_end > o->cam.clip_start)) o->cam.clip_end = o->cam.clip_start + 1000.0f;
        return;
    }
    // Blender: angle_y = yfov with a vertical sensor fit. Tlender: 36 mm on the larger side of the image.
    const JsonValue* pc = json_get(cam, "perspective");
    o->cam.clip_start = (float)json_get_num(pc, "znear", 0.1);
    if (json_get(pc, "zfar")) o->cam.clip_end = (float)json_get_num(pc, "zfar", 1000.0); // none: infinite (keep 1000)
    if (!(o->cam.clip_end > o->cam.clip_start)) o->cam.clip_end = o->cam.clip_start + 1000.0f;
    float yfov = (float)json_get_num(pc, "yfov", 0.8);
    double half_v = tan(yfov * 0.5), half_h = half_v * aspect;
    double half_big = aspect >= 1.0f ? half_h : half_v;
    o->cam_lens_mm = (float)(18.0 / (half_big > 1e-6 ? half_big : 1e-6));
}

static void make_light(Imp* c, Object* o, int glight) {
    const JsonValue* l = gltf_item(c->d->lights, glight);
    const char* type = json_get_str(l, "type", "point");
    float intensity = (float)json_get_num(l, "intensity", 1.0);
    float col[3] = { 1, 1, 1 };
    json_get_floats(l, "color", col, 3);
    memcpy(o->light_color, col, sizeof col);
    o->light_radius = 0.0f; // Blender's importer: no soft shadows
    if (strcmp(type, "directional") == 0) {
        o->light_type = LIGHT_SUN;
        o->light_power_w = json_get(l, "intensity") ? intensity / GLTF_WATTS_TO_LUMENS : 1.0f;
    } else {
        o->light_type = strcmp(type, "spot") == 0 ? LIGHT_SPOT : LIGHT_POINT;
        o->light_power_w = json_get(l, "intensity") ? intensity / GLTF_WATTS_TO_LUMENS * 4.0f * TL_PI : 10.0f;
        const JsonValue* sp = json_get(l, "spot");
        if (o->light_type == LIGHT_SPOT && sp) {
            float outer = (float)json_get_num(sp, "outerConeAngle", TL_PI / 4.0);
            float inner = (float)json_get_num(sp, "innerConeAngle", 0.0);
            o->light_spot_size = outer * 2.0f;
            o->light_spot_blend = outer > 0.0f ? 1.0f - inner / outer : 0.0f;
        }
    }
}

static bool create_bones(Imp* c, int arma_id) {
    Object* ao = &c->s->objects[c->vn[arma_id].object];
    Armature* a = &c->s->armatures[ao->armature];
    vec3 at, as;
    float ar[4];
    vn_trs(&c->vn[arma_id], &at, ar, &as);
    float maxs = fmaxf(as.x, fmaxf(as.y, as.z));
    if (maxs <= 0.0f) maxs = 1.0f;
    int* ids = malloc(sizeof(int) * ((size_t)c->nvn + 1));
    int* stack = malloc(sizeof(int) * ((size_t)c->nvn + 1));
    if (!ids || !stack) {
        free(ids);
        free(stack);
        return false;
    }
    int n = 0, top = 0;
    for (int k = c->vn[arma_id].nkids - 1; k >= 0; k--) stack[top++] = c->vn[arma_id].kids[k];
    while (top > 0) {
        int id = stack[--top];
        if (c->vn[id].type != VN_BONE) continue;
        ids[n++] = id;
        for (int k = c->vn[id].nkids - 1; k >= 0; k--) stack[top++] = c->vn[id].kids[k];
    }
    free(stack);
    vec3 bmin = v3(1e30f, 1e30f, 1e30f), bmax = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < n; i++) {
        VNode* v = &c->vn[ids[i]];
        vec3 head = mat4_mul_point(v->edit_arma, v3(0, 0, 0));
        vec3 dir = v3_norm(v3_sub(mat4_mul_point(v->edit_arma, v3(0, 1, 0)), head));
        vec3 tail = v3_add(head, v3_scale(dir, v->bone_length / maxs));
        int b = armature_add_bone(a, vn_name(v), head, tail);
        if (b < 0) {
            free(ids);
            return false;
        }
        v->bone = b;
        Bone* bn = &a->bones[b];
        bn->roll = bone_roll_from_z(head, tail, mat4_mul_dir(v->edit_arma, v3(0, 0, 1)));
        bn->connected = false;
        bn->select = bn->select_head = bn->select_tail = false;
        bmin = v3_min(bmin, v3_min(head, tail));
        bmax = v3_max(bmax, v3_max(head, tail));
    }
    for (int i = 0; i < n; i++) {
        VNode* v = &c->vn[ids[i]];
        if (v->parent >= 0 && c->vn[v->parent].type == VN_BONE && c->vn[v->parent].bone >= 0)
            a->bones[v->bone].parent = c->vn[v->parent].bone;
    }
    // Pose: the node's transform relative to its edit bone
    float min_dim = 1e30f;
    for (int k = 0; k < 3; k++) {
        float dim = v3_get(bmax, k) - v3_get(bmin, k);
        if (dim > 1e-6f && dim < min_dim) min_dim = dim;
    }
    if (min_dim > 1e29f) min_dim = 1.0f;
    for (int i = 0; i < n; i++) {
        VNode* v = &c->vn[ids[i]];
        vec3 t, s;
        float r[4];
        vn_trs(v, &t, r, &s);
        float einv[4];
        qinv(v->edit_r, einv);
        Bone* bn = &a->bones[v->bone];
        bn->loc = qrot(einv, v3_sub(t, v->edit_t));
        qmul(einv, r, bn->quat);
        bn->scale = s;
        // Blender's display: an ico sphere for every bone (custom shape), 5% of the armature's smallest side
        bn->shape = BSHAPE_SPHERE;
        float len = v->bone_length / maxs;
        bn->shape_scale = len > 1e-6f ? min_dim * 0.05f / len : 1.0f;
    }
    a->in_front = true;
    a->show_shapes = true;
    a->active = n ? 0 : -1;
    a->revision++;
    c->rep->bones += n;
    free(ids);
    return true;
}

static bool create_object(Imp* c, int id) {
    VNode* v = &c->vn[id];
    Object* o = NULL;
    int mm = -1;
    if (v->mesh_node >= 0) {
        const JsonValue* n = gltf_item(c->d->nodes, v->mesh_node);
        int gmesh = json_get_int(n, "mesh", -1);
        int skin = c->opt->armatures ? json_get_int(n, "skin", -1) : -1;
        if (gmesh < 0 || gmesh >= (int)json_len(c->d->meshes)) {
            o = new_object(c, OBJ_EMPTY, v->name ? v->name : "Invalid Mesh Index");
        } else {
            mm = make_mesh(c, gmesh, skin);
            if (mm < 0) return false;
            v = &c->vn[id];
            const char* mname = json_get_str(json_at(c->d->meshes, (size_t)gmesh), "name", "");
            char tmp[TL_NAME_LEN];
            snprintf(tmp, sizeof tmp, "%s", mname[0] ? mname : "");
            if (!tmp[0]) snprintf(tmp, sizeof tmp, "Mesh_%d", gmesh);
            o = new_object(c, OBJ_MESH, v->name ? v->name : tmp);
            if (!o) return false;
            MeshMade* md = &c->made[mm];
            o->mesh = md->mesh;
            c->s->meshes[md->mesh].refcount++;
            o->slot_count = md->nslots;
            for (int k = 0; k < md->nslots; k++) o->mat_slots[k] = md->slots[k];
            if (skin >= 0) {
                const JsonValue* joints = json_get(gltf_item(c->d->skins, skin), "joints");
                int j0 = json_int(json_at(joints, 0), -1);
                int arma = j0 >= 0 && j0 < (int)json_len(c->d->nodes) ? c->vn[vn_of_node(j0)].bone_arma : -1;
                if (arma >= 0 && c->vn[arma].object >= 0) {
                    o->deform_modifier = true;
                    o->deform_armature = c->vn[arma].object;
                    snprintf(o->deform_name, sizeof o->deform_name, "Armature");
                }
            }
        }
    } else if (v->camera_node >= 0 && c->opt->cameras) {
        int gcam = json_get_int(gltf_item(c->d->nodes, v->camera_node), "camera", -1);
        const char* cname = json_get_str(gltf_item(c->d->cameras, gcam), "name", "");
        o = new_object(c, OBJ_CAMERA, v->name ? v->name : cname[0] ? cname : "Camera");
        if (o) make_camera(c, o, gcam);
    } else if (v->light_node >= 0 && c->opt->lights) {
        int gl = json_get_int(json_get(json_get(gltf_item(c->d->nodes, v->light_node), "extensions"), "KHR_lights_punctual"), "light", -1);
        const JsonValue* l = gltf_item(c->d->lights, gl);
        const char* type = json_get_str(l, "type", "point");
        const char* lname = json_get_str(l, "name", "");
        const char* def = strcmp(type, "directional") == 0 ? "Sun" : strcmp(type, "spot") == 0 ? "Spot" : "Point";
        o = new_object(c, OBJ_LIGHT, v->name ? v->name : lname[0] ? lname : def);
        if (o) make_light(c, o, gl);
    } else if (v->is_arma) {
        o = new_object(c, OBJ_ARMATURE, v->name ? v->name : v->arma_name);
        if (o) {
            int ai = scene_alloc_armature(c->s);
            if (ai < 0) return false;
            o = &c->s->objects[c->s->object_count - 1];
            o->armature = ai;
            c->s->armatures[ai].refcount = 1;
        }
    } else {
        o = new_object(c, OBJ_EMPTY, vn_name(v));
        if (o) o->empty_size = empty_display_size(c, id);
    }
    if (!o) return false;
    int oi = (int)(o - c->s->objects);
    v = &c->vn[id];
    v->object = oi;
    vec3 t, s;
    float r[4];
    vn_trs(v, &t, r, &s);
    o->loc = t;
    o->rot = mat4_to_euler_xyz(mat4_from_quat(r));
    o->scale = s;
    if (v->parent >= 0) {
        const VNode* p = &c->vn[v->parent];
        if (p->type == VN_OBJECT && p->object >= 0) {
            o->parent = p->object;
            o->parent_type = PARENT_OBJECT;
        } else if (p->type == VN_BONE && p->bone_arma >= 0 && c->vn[p->bone_arma].object >= 0 && p->bone >= 0) {
            o->parent = c->vn[p->bone_arma].object;
            o->parent_type = PARENT_BONE;
            const Armature* a = &c->s->armatures[c->s->objects[o->parent].armature];
            snprintf(o->parent_bone, sizeof o->parent_bone, "%s", a->bones[p->bone].name);
            o->loc = v3_add(o->loc, v3(0, -p->bone_length, 0));
        }
    }
    if (v->is_arma && !create_bones(c, id)) return false;
    return true;
}

static bool create_objects(Imp* c) {
    int made = 0;
    int* stack = malloc(sizeof(int) * ((size_t)c->nvn + 1));
    if (!stack) return false;
    int top = 0;
    bool ok = true;
    stack[top++] = VN_ROOT_ID;
    while (top > 0 && ok) {
        int id = stack[--top];
        VNode* v = &c->vn[id];
        if (!v->in_scene) continue; // a node of another scene (with its children)
        if (v->type == VN_OBJECT) {
            ok = create_object(c, id);
            task_step(0.25f + 0.5f * (float)++made / (float)(c->nvn > 0 ? c->nvn : 1));
        }
        v = &c->vn[id];
        for (int k = v->nkids - 1; k >= 0; k--) stack[top++] = v->kids[k];
    }
    free(stack);
    return ok;
}

// --- Animations ----------------------------------------------------------------------------------

typedef struct ActOf {
    int object, action;
} ActOf;

// Keys of a curve from scratch (handles computed once at the end). interp: INTERP_*. handles: CUBICSPLINE tangents as
// (left value, right value) per key, NULL for automatic.
static bool set_keys(FCurve* fc, const float* frames, const float* values, int n, int interp, const float* handles) {
    FCurve tmp;
    fcurve_init(&tmp, "", CH_LOC_X, "");
    fcurve_insert(&tmp, 0.0f, 0.0f);
    BezKey proto = tmp.keys[0];
    fcurve_free(&tmp);
    BezKey* keys = realloc(fc->keys, sizeof(BezKey) * (size_t)(n > 0 ? n : 1));
    if (!keys) return false;
    fc->keys = keys;
    fc->cap = n > 0 ? n : 1;
    fc->count = 0;
    for (int i = 0; i < n; i++) {
        if (fc->count && frames[i] <= fc->keys[fc->count - 1].frame) continue; // not increasing: dropped
        BezKey* k = &fc->keys[fc->count++];
        *k = proto;
        k->frame = k->lx = k->rx = frames[i];
        k->value = k->ly = k->ry = values[i];
        k->interp = (uint8_t)interp;
        if (handles) {
            k->hl = k->hr = HANDLE_FREE;
            float dl = i > 0 ? (frames[i] - frames[i - 1]) / 3.0f : (i + 1 < n ? (frames[i + 1] - frames[i]) / 3.0f : 1.0f);
            float dr = i + 1 < n ? (frames[i + 1] - frames[i]) / 3.0f : dl;
            k->lx = frames[i] - dl;
            k->ly = values[i] - handles[2 * i] * dl;
            k->rx = frames[i] + dr;
            k->ry = values[i] + handles[2 * i + 1] * dr;
        }
    }
    if (!handles) fcurve_handles_recalc(fc);
    return true;
}

static int action_for(Imp* c, ActOf** list, int* n, int* cap, int object, const char* track, bool multi) {
    for (int i = 0; i < *n; i++)
        if ((*list)[i].object == object) return (*list)[i].action;
    char name[TL_ACTION_NAME_LEN];
    if (multi) snprintf(name, sizeof name, "%.30s_%.30s", track, c->s->objects[object].name);
    else snprintf(name, sizeof name, "%s", track);
    int ai = scene_add_action(c->s, name);
    if (ai < 0) return -1;
    if (*n == *cap) {
        int nc = *cap ? *cap * 2 : 8;
        ActOf* l = realloc(*list, sizeof *l * (size_t)nc);
        if (!l) return -1;
        *list = l;
        *cap = nc;
    }
    (*list)[(*n)++] = (ActOf){ object, ai };
    return ai;
}

// The sampler's value at time t (seconds): STEP, LINEAR (components; Blender's LINEAR keys evaluate so) or CUBICSPLINE.
static void sample_at(const float* in, const float* out, int n, int comps, int interp, float t, float* res) {
    if (t <= in[0] || n == 1) {
        for (int k = 0; k < comps; k++) res[k] = interp == 2 ? out[(0 * 3 + 1) * comps + k] : out[k];
        return;
    }
    if (t >= in[n - 1]) {
        for (int k = 0; k < comps; k++) res[k] = interp == 2 ? out[((n - 1) * 3 + 1) * comps + k] : out[(n - 1) * comps + k];
        return;
    }
    int i = 0;
    while (i + 1 < n && in[i + 1] <= t) i++;
    float dt = in[i + 1] - in[i], u = dt > 0 ? (t - in[i]) / dt : 0.0f;
    for (int k = 0; k < comps; k++) {
        if (interp == 0) res[k] = out[i * comps + k];
        else if (interp == 1) res[k] = out[i * comps + k] * (1 - u) + out[(i + 1) * comps + k] * u;
        else {
            float p0 = out[(i * 3 + 1) * comps + k], m0 = out[(i * 3 + 2) * comps + k] * dt;
            float p1 = out[((i + 1) * 3 + 1) * comps + k], m1 = out[((i + 1) * 3) * comps + k] * dt;
            float u2 = u * u, u3 = u2 * u;
            res[k] = (2 * u3 - 3 * u2 + 1) * p0 + (u3 - 2 * u2 + u) * m0 + (-2 * u3 + 3 * u2) * p1 + (u3 - u2) * m1;
        }
    }
}

static bool import_channel(Imp* c, Action* act, const VNode* v, const char* path, const float* in, const float* out_raw,
                           int n, int interp) {
    bool bone = v->type == VN_BONE;
    const Object* o = bone ? &c->s->objects[c->vn[v->bone_arma].object] : &c->s->objects[v->object];
    const char* bname = "";
    if (bone) bname = c->s->armatures[o->armature].bones[v->bone].name;
    int comps = strcmp(path, "rotation") == 0 ? 4 : 3;
    // Values and tangents in Tlender's terms (linear maps, so the tangents follow the same map without offsets)
    int per = interp == 2 ? 3 : 1;
    float* frames = malloc(sizeof(float) * (size_t)n);
    float* vals = malloc(sizeof(float) * (size_t)n * (size_t)per * 4);
    if (!frames || !vals) {
        free(frames);
        free(vals);
        return false;
    }
    for (int i = 0; i < n; i++) frames[i] = in[i] * c->fps;
    float einv[4];
    qinv(v->edit_r, einv);
    float tmp[4], q[4];
    for (int i = 0; i < n * per; i++) {
        const float* src = out_raw + (size_t)i * (size_t)comps;
        float* dst = vals + (size_t)i * 4;
        bool tangent = interp == 2 && i % 3 != 1;
        if (comps == 3 && strcmp(path, "translation") == 0) {
            vec3 t = qrot(v->ra, gltf_loc_in(src));
            if (bone) t = qrot(einv, tangent ? t : v3_sub(t, v->edit_t));
            else if (!tangent && v->parent >= 0 && c->vn[v->parent].type == VN_BONE) t = v3_add(t, v3(0, -c->vn[v->parent].bone_length, 0));
            dst[0] = t.x, dst[1] = t.y, dst[2] = t.z;
        } else if (comps == 3) {
            vec3 s = scale_swap(v->rb, gltf_scale_in(src));
            dst[0] = s.x, dst[1] = s.y, dst[2] = s.z;
        } else {
            gltf_quat_in(src, q);
            qmul(v->ra, q, tmp);
            qmul(tmp, v->rb, q);
            if (bone) {
                qmul(einv, q, tmp);
                qset(q, tmp);
            }
            memcpy(dst, q, sizeof q);
        }
    }
    // Quaternion continuity (Blender flips a key on the far side of the previous one; tangents with it)
    if (comps == 4) {
        float* prev = NULL;
        for (int i = 0; i < n; i++) {
            float* val = vals + ((size_t)i * (size_t)per + (per == 3 ? 1 : 0)) * 4;
            if (prev && val[0] * prev[0] + val[1] * prev[1] + val[2] * prev[2] + val[3] * prev[3] < 0) {
                for (int k = 0; k < per; k++)
                    for (int e = 0; e < 4; e++) vals[((size_t)i * (size_t)per + (size_t)k) * 4 + (size_t)e] *= -1.0f;
            }
            prev = val;
        }
    }
    int key_interp = interp == 0 ? INTERP_CONSTANT : interp == 1 ? INTERP_LINEAR : INTERP_BEZIER;
    bool ok = true;
    float* kv = malloc(sizeof(float) * (size_t)n);
    float* kh = interp == 2 ? malloc(sizeof(float) * 2 * (size_t)n) : NULL;
    if (!kv || (interp == 2 && !kh)) ok = false;
    if (ok && !bone && comps == 4) {
        // Tlender objects rotate by Euler XYZ: the quaternion curve sampled at the keys and every frame between them
        free(kv);
        free(kh);
        kv = kh = NULL;
        float f0 = frames[0], f1 = frames[n - 1];
        int extra = interp == 0 ? 0 : (int)(floorf(f1) - ceilf(f0)) + 1;
        if (extra < 0) extra = 0;
        if (extra > 1000000) extra = 1000000;
        int cap = n + extra;
        float* sf = malloc(sizeof(float) * (size_t)cap);
        float* se = malloc(sizeof(float) * 3 * (size_t)cap);
        int ns = 0;
        if (!sf || !se) ok = false;
        if (ok) {
            // The key frames and (LINEAR, CUBICSPLINE) the whole frames between them, sorted, without repeats
            int ki = 0;
            float fr = ceilf(f0);
            for (int e = 0; ki < n || e < extra;) {
                float next;
                if (e < extra && (ki >= n || fr + (float)e < frames[ki])) next = fr + (float)e++;
                else next = frames[ki++];
                if (ns && next <= sf[ns - 1] + 1e-4f) continue;
                sf[ns++] = next;
            }
            vec3 prev = o->rot;
            for (int i = 0; i < ns; i++) {
                float qv[4];
                sample_at(in, vals, n, 4, interp, sf[i] / c->fps, qv);
                quat_normalize(qv);
                vec3 e = mat4_to_euler_compat(mat4_from_quat(qv), prev);
                prev = e;
                se[3 * i] = e.x, se[3 * i + 1] = e.y, se[3 * i + 2] = e.z;
            }
            for (int k = 0; k < 3 && ok; k++) {
                FCurve* fc = action_ensure_curve(act, "", CH_ROT_X + k, "");
                float* comp = malloc(sizeof(float) * (size_t)(ns ? ns : 1));
                if (!fc || !comp) ok = false;
                for (int i = 0; ok && i < ns; i++) comp[i] = se[3 * i + k];
                if (ok) ok = set_keys(fc, sf, comp, ns, interp == 0 ? INTERP_CONSTANT : INTERP_LINEAR, NULL);
                free(comp);
            }
        }
        free(sf);
        free(se);
    } else if (ok) {
        static const int CH_T[3] = { CH_LOC_X, CH_LOC_Y, CH_LOC_Z }, CH_S[3] = { CH_SCALE_X, CH_SCALE_Y, CH_SCALE_Z };
        static const int CH_Q[4] = { CH_ROT_W, CH_ROT_X, CH_ROT_Y, CH_ROT_Z };
        bool trans = strcmp(path, "translation") == 0;
        for (int k = 0; k < comps && ok; k++) {
            int ch = comps == 4 ? CH_Q[k] : trans ? CH_T[k] : CH_S[k];
            FCurve* fc = action_ensure_curve(act, bname, ch, "");
            if (!fc) {
                ok = false;
                break;
            }
            for (int i = 0; i < n; i++) {
                kv[i] = vals[((size_t)i * (size_t)per + (per == 3 ? 1 : 0)) * 4 + (size_t)k];
                if (kh) { // per frame: tangents are per second
                    kh[2 * i] = vals[((size_t)i * 3) * 4 + (size_t)k] / c->fps;
                    kh[2 * i + 1] = vals[((size_t)i * 3 + 2) * 4 + (size_t)k] / c->fps;
                }
            }
            ok = set_keys(fc, frames, kv, n, key_interp, kh);
        }
    }
    free(kv);
    free(kh);
    free(frames);
    free(vals);
    return ok;
}

// A "weights" channel: one curve per morph target, on the shape key values (key_blocks["name"].value) of the node's
// mesh. False when it can't be used (no mesh with keys, sizes that don't match).
static bool import_weights(Imp* c, const JsonValue* ch, const JsonValue* samplers, int g, ActOf** acts, int* nacts, int* capacts,
                           const char* track, bool multi) {
    if (g < 0 || g >= (int)json_len(c->d->nodes)) return false;
    const VNode* v = &c->vn[vn_of_node(g)];
    int ob = v->type == VN_BONE ? -1 : v->object;
    if (ob < 0 || c->s->objects[ob].type != OBJ_MESH || c->s->objects[ob].mesh < 0) {
        // The mesh left its node (a skinned mesh moved under the armature, the data of a bone): the weights follow it
        ob = -1;
        for (int i = 0; i < c->nvn && ob < 0; i++) {
            int o = c->vn[i].mesh_node == g ? c->vn[i].object : -1;
            if (o >= 0 && c->s->objects[o].type == OBJ_MESH && c->s->objects[o].mesh >= 0) ob = o;
        }
        if (ob < 0) return false;
    }
    const Mesh* m = &c->s->meshes[c->s->objects[ob].mesh];
    int nt = m->sk ? m->sk->count - 1 : 0;
    if (nt <= 0) return false;
    const JsonValue* smp = gltf_item(samplers, json_get_int(ch, "sampler", -1));
    const char* ip = json_get_str(smp, "interpolation", "LINEAR");
    int interp = strcmp(ip, "STEP") == 0 ? 0 : strcmp(ip, "CUBICSPLINE") == 0 ? 2 : 1;
    int nin, cin, nout, cout;
    float* in = gltf_read_floats(c->d, json_get_int(smp, "input", -1), &nin, &cin);
    float* out = gltf_read_floats(c->d, json_get_int(smp, "output", -1), &nout, &cout);
    int per = interp == 2 ? 3 : 1;
    bool ok = in && out && cin == 1 && cout == 1 && nin > 0 && nout == nin * nt * per;
    float* frames = ok ? malloc(sizeof(float) * (size_t)nin) : NULL;
    float* kv = ok ? malloc(sizeof(float) * (size_t)nin) : NULL;
    float* kh = ok && interp == 2 ? malloc(sizeof(float) * 2 * (size_t)nin) : NULL;
    if (!frames || !kv || (interp == 2 && !kh)) ok = false;
    int act = ok ? action_for(c, acts, nacts, capacts, ob, track, multi) : -1;
    if (act < 0) ok = false;
    for (int i = 0; ok && i < nin; i++) frames[i] = in[i] * c->fps;
    for (int t = 0; ok && t < nt; t++) {
        for (int i = 0; i < nin; i++) {
            // CUBICSPLINE: per key the in-tangents, the values, the out-tangents of every target
            kv[i] = out[((size_t)i * (size_t)per + (per == 3 ? 1 : 0)) * (size_t)nt + (size_t)t];
            if (kh) {
                kh[2 * i] = out[((size_t)i * 3) * (size_t)nt + (size_t)t] / c->fps;
                kh[2 * i + 1] = out[((size_t)i * 3 + 2) * (size_t)nt + (size_t)t] / c->fps;
            }
        }
        char path[TL_CURVE_PROP_LEN];
        shapekey_value_path(m->sk->keys[t + 1].name, path, sizeof path);
        FCurve* fc = action_ensure_curve(&c->s->actions[act], "", CH_PROP, path);
        ok = fc && set_keys(fc, frames, kv, nin, interp == 0 ? INTERP_CONSTANT : interp == 1 ? INTERP_LINEAR : INTERP_BEZIER, kh);
    }
    free(in);
    free(out);
    free(frames);
    free(kv);
    free(kh);
    return ok;
}

static bool import_animations(Imp* c) {
    int na = (int)json_len(c->d->animations);
    if (!na || !c->opt->animation) return true;
    char (*tracks)[TL_ACTION_NAME_LEN] = calloc((size_t)na, TL_ACTION_NAME_LEN);
    int* first_of = calloc((size_t)c->s->object_count + 1, sizeof(int));
    if (!tracks || !first_of) {
        free(tracks);
        free(first_of);
        return false;
    }
    for (int i = 0; i < c->s->object_count; i++) first_of[i] = -1;
    bool ok = true;
    for (int ai = 0; ai < na && ok; ai++) {
        const JsonValue* an = json_at(c->d->animations, (size_t)ai);
        const char* nm = json_get_str(an, "name", "");
        char want[TL_ACTION_NAME_LEN];
        if (nm[0]) snprintf(want, sizeof want, "%s", nm);
        else snprintf(want, sizeof want, "Anim_%d", ai);
        snprintf(tracks[ai], TL_ACTION_NAME_LEN, "%s", want);
        for (int n = 1; n < 1000; n++) {
            bool taken = false;
            for (int k = 0; k < ai && !taken; k++) taken = strcmp(tracks[k], tracks[ai]) == 0;
            if (!taken) break;
            snprintf(tracks[ai], TL_ACTION_NAME_LEN, "%.55s.%03d", want, n);
        }
        const JsonValue* chans = json_get(an, "channels");
        const JsonValue* samplers = json_get(an, "samplers");
        // Objects this animation moves (one action each)
        int* objs = calloc((size_t)c->s->object_count + 1, sizeof(int));
        int nobj = 0;
        for (size_t k = 0; k < json_len(chans) && objs; k++) {
            const JsonValue* tg = json_get(json_at(chans, k), "target");
            int g = json_get_int(tg, "node", -1);
            if (g < 0 || g >= (int)json_len(c->d->nodes)) continue;
            const VNode* v = &c->vn[vn_of_node(g)];
            int ob = v->type == VN_BONE ? (v->bone_arma >= 0 ? c->vn[v->bone_arma].object : -1) : v->object;
            if (ob < 0) continue;
            bool seen = false;
            for (int q = 0; q < nobj && !seen; q++) seen = objs[q] == ob;
            if (!seen) objs[nobj++] = ob;
        }
        ActOf* acts = NULL;
        int nacts = 0, capacts = 0;
        for (size_t k = 0; k < json_len(chans) && ok; k++) {
            const JsonValue* ch = json_at(chans, k);
            const JsonValue* tg = json_get(ch, "target");
            const char* path = json_get_str(tg, "path", "");
            int g = json_get_int(tg, "node", -1);
            if (strcmp(path, "weights") == 0) { // morph target weights: the shape key values
                if (!import_weights(c, ch, samplers, g, &acts, &nacts, &capacts, tracks[ai], nobj > 1)) c->weight_channels++;
                continue;
            }
            if (strcmp(path, "pointer") == 0 || g < 0) {
                c->pointer_channels++;
                continue;
            }
            if (strcmp(path, "translation") != 0 && strcmp(path, "rotation") != 0 && strcmp(path, "scale") != 0) continue;
            if (g >= (int)json_len(c->d->nodes)) continue;
            const VNode* v = &c->vn[vn_of_node(g)];
            int ob = v->type == VN_BONE ? (v->bone_arma >= 0 ? c->vn[v->bone_arma].object : -1) : v->object;
            if (ob < 0 || (v->type == VN_BONE && v->bone < 0)) continue;
            const JsonValue* smp = gltf_item(samplers, json_get_int(ch, "sampler", -1));
            const char* ip = json_get_str(smp, "interpolation", "LINEAR");
            int interp = strcmp(ip, "STEP") == 0 ? 0 : strcmp(ip, "CUBICSPLINE") == 0 ? 2 : 1;
            int nin, cin, nout, cout;
            float* in = gltf_read_floats(c->d, json_get_int(smp, "input", -1), &nin, &cin);
            float* out = gltf_read_floats(c->d, json_get_int(smp, "output", -1), &nout, &cout);
            int want_c = strcmp(path, "rotation") == 0 ? 4 : 3;
            if (in && out && cin == 1 && cout == want_c && nin > 0 && nout == nin * (interp == 2 ? 3 : 1)) {
                int act = action_for(c, &acts, &nacts, &capacts, ob, tracks[ai], nobj > 1);
                if (act < 0) ok = false;
                else ok = import_channel(c, &c->s->actions[act], v, path, in, out, nin, interp);
            }
            free(in);
            free(out);
        }
        for (int i = 0; i < nacts; i++) {
            action_touch(&c->s->actions[acts[i].action]);
            // The first animation plays (Blender restores it); an object it leaves out plays the first one that moves
            // it (Blender keeps those in the NLA, which Tlender doesn't have)
            if (first_of[acts[i].object] < 0) first_of[acts[i].object] = acts[i].action;
            c->rep->actions++;
        }
        free(acts);
        free(objs);
    }
    for (int i = 0; i < c->s->object_count; i++)
        if (first_of[i] >= 0) c->s->objects[i].layer_action[0] = first_of[i];
    free(tracks);
    free(first_of);
    return ok;
}

// The VRM spring bones (io_gltf_vrm.c) on the bones made from the nodes.
static bool import_vrm(Imp* c) {
    int nn = (int)json_len(c->d->nodes);
    int* obj = malloc(sizeof(int) * ((size_t)nn + 1));
    int* bone = malloc(sizeof(int) * ((size_t)nn + 1));
    if (!obj || !bone) {
        free(obj), free(bone);
        return false;
    }
    for (int i = 0; i < nn; i++) obj[i] = bone[i] = -1;
    for (int i = 0; i < c->nvn; i++) {
        const VNode* v = &c->vn[i];
        if (v->type != VN_BONE || v->gnode < 0 || v->gnode >= nn || v->bone < 0 || v->bone_arma < 0) continue;
        obj[v->gnode] = c->vn[v->bone_arma].object;
        bone[v->gnode] = v->bone;
    }
    gltf_vrm_import(c->d, c->s, obj, bone, c->rep);
    free(obj), free(bone);
    return true;
}

// --- Entry -----------------------------------------------------------------------------------

static void report(Imp* c) {
    IoReport* r = c->rep;
    if (c->extracted_images) io_report_warn(r, TR("%d imagens embutidas extraídas para %s"), c->extracted_images, c->image_dir);
    if (c->missing_images) io_report_warn(r, TR("%d imagens não encontradas"), c->missing_images);
    if (c->unsupported_images) io_report_warn(r, TR("%d imagens em formato que o Tlender não lê (WebP/KTX2)"), c->unsupported_images);
    if (c->skipped_prims) io_report_warn(r, TR("%d primitivas ignoradas (pontos, linhas ou compressão Draco)"), c->skipped_prims);
    if (c->weight_channels) io_report_warn(r, TR("%d canais de animação de morph targets ignorados"), c->weight_channels);
    if (c->pointer_channels) io_report_warn(r, TR("%d canais de KHR_animation_pointer ignorados"), c->pointer_channels);
    if (c->vcolor_prims) io_report_warn(r, TR("%d primitivas com cores de vértice (ignoradas)"), c->vcolor_prims);
    if (c->extra_uvs) io_report_warn(r, TR("%d primitivas com mais de um mapa UV (só o primeiro)"), c->extra_uvs);
    if (c->other_texcoord) io_report_warn(r, TR("%d texturas usam outro mapa UV (lidas no primeiro)"), c->other_texcoord);
    if (c->occlusion) io_report_warn(r, TR("%d materiais com oclusão (não usada pelo render)"), c->occlusion);
    if (c->unlit) io_report_warn(r, TR("%d materiais sem iluminação (KHR_materials_unlit) viraram Principled"), c->unlit);
    if (c->specgloss) io_report_warn(r, TR("%d materiais especular-glossiness aproximados"), c->specgloss);
    if (c->texture_factor_lost + c->sheen_tex + c->spec_tex)
        io_report_warn(r, TR("%d texturas de revestimento, aveludado ou especular ignoradas"), c->texture_factor_lost + c->sheen_tex + c->spec_tex);
    if (c->volume) io_report_warn(r, TR("%d materiais com volume (KHR_materials_volume) ignorado"), c->volume);
    if (c->ortho_cams) io_report_warn(r, TR("%d câmeras ortográficas viraram perspectiva"), c->ortho_cams);
    if (c->other_scene_nodes) io_report_warn(r, TR("%d nós de outras cenas do arquivo não importados"), c->other_scene_nodes);
    if (c->too_many_slots) io_report_warn(r, TR("%d malhas com mais de %d materiais"), c->too_many_slots, TL_MAX_SLOTS);
    if (c->instancing) io_report_warn(r, TR("%d nós com EXT_mesh_gpu_instancing (só a malha original)"), c->instancing);
}

bool gltf_import_file_ex(Scene* s, const char* path, const IoImportOptions* opt, IoReport* rep, const char* image_dir,
                         char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoImportOptions defaults;
    if (!opt) {
        io_format_defaults(&g_io_gltf, &defaults, NULL);
        opt = &defaults;
    }
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    static GltfDoc doc;
    if (!gltf_doc_load(&doc, path, err, err_cap)) return false;
    // Required extensions Tlender cannot read
    const JsonValue* req = json_get(doc.root, "extensionsRequired");
    for (size_t i = 0; i < json_len(req); i++) {
        const char* e = json_str(json_at(req, i), "");
        static const char* const ok_ext[] = { "KHR_lights_punctual", "KHR_texture_transform", "KHR_mesh_quantization",
                                              "KHR_materials_emissive_strength", "KHR_materials_ior",
                                              "KHR_materials_transmission", "KHR_materials_clearcoat", "KHR_materials_sheen",
                                              "KHR_materials_specular", "KHR_materials_unlit", "KHR_materials_volume",
                                              "KHR_materials_pbrSpecularGlossiness", "EXT_texture_webp", "VRMC_springBone" };
        bool known = false;
        for (size_t k = 0; k < sizeof ok_ext / sizeof ok_ext[0]; k++) known |= strcmp(e, ok_ext[k]) == 0;
        if (!known) {
            if (err && err_cap) snprintf(err, err_cap, TR("O arquivo exige a extensão %s, que o Tlender não lê."), e);
            gltf_doc_free(&doc);
            return false;
        }
    }
    static Scene tmp;
    scene_init_empty(&tmp);
    Imp c;
    memset(&c, 0, sizeof c);
    c.d = &doc;
    c.s = &tmp;
    c.dst = s;
    c.opt = opt;
    c.rep = rep;
    c.fps = s->fps > 0 ? s->fps : 24.0f;
    c.image_dir_opt = image_dir;
    int nmat = (int)json_len(doc.materials), nimg = (int)json_len(doc.images), nn = (int)json_len(doc.nodes);
    c.mat_of = malloc(sizeof(int) * ((size_t)nmat + 1));
    c.img_path = calloc((size_t)nimg + 1, TL_IMAGE_PATH_LEN);
    c.img_state = calloc((size_t)nimg + 1, 1);
    c.node_animated = calloc((size_t)nn + 1, sizeof(bool));
    bool ok = c.mat_of && c.img_path && c.img_state && c.node_animated;
    for (int i = 0; ok && i < nmat; i++) c.mat_of[i] = -2;
    for (size_t a = 0; ok && a < json_len(doc.animations); a++) {
        const JsonValue* chans = json_get(json_at(doc.animations, a), "channels");
        for (size_t k = 0; k < json_len(chans); k++) {
            int g = json_get_int(json_get(json_at(chans, k), "target"), "node", -1);
            if (g >= 0 && g < nn) c.node_animated[g] = true;
        }
    }
    if (ok) ok = build_vnodes(&c);
    if (ok && opt->armatures) ok = mark_bones(&c) && move_skinned(&c);
    if (ok) ok = fixup_multitype(&c);
    if (ok) {
        correct_cameras_lights(&c);
        if (opt->armatures) {
            pick_bind_pose(&c);
            ok = prettify_bones(&c);
        }
    }
    bool prof = getenv("TLENDER_GLTF_PROFILE") != NULL;
    double tp = tl_time_seconds();
    if (prof) printf("  gltf: arquivo %.1f ms\n", (tp - t0) * 1000.0);
    task_step(0.25f); // the file read
    if (ok) ok = create_objects(&c);
    if (ok && opt->armatures) ok = import_vrm(&c);
    if (prof) printf("  gltf: objetos e malhas %.1f ms\n", (tl_time_seconds() - tp) * 1000.0), tp = tl_time_seconds();
    task_step(0.75f);
    if (ok) ok = import_animations(&c);
    if (prof) printf("  gltf: animações %.1f ms\n", (tl_time_seconds() - tp) * 1000.0), tp = tl_time_seconds();
    if (ok) {
        report(&c);
        for (int i = 0; i < nimg; i++) rep->images += c.img_state[i] == 1;
        for (int i = 0; i < tmp.armature_cap; i++) rep->armatures += tmp.armatures[i].used;
    }
    for (int i = 0; i < c.nvn; i++) free(c.vn[i].kids);
    free(c.vn);
    free(c.mat_of);
    free(c.img_path);
    free(c.img_state);
    free(c.made);
    free(c.node_animated);
    gltf_doc_free(&doc);
    if (!ok) {
        scene_clear(&tmp);
        if (err && err_cap && !err[0]) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    int bones = rep->bones, verts = rep->vertices, faces = rep->faces, images = rep->images;
    ok = io_import_finish(s, &tmp, opt, rep, err, err_cap);
    if (prof) printf("  gltf: anexar e avaliar %.1f ms\n", (tl_time_seconds() - tp) * 1000.0);
    rep->bones = bones;
    rep->vertices = verts;
    rep->faces = faces;
    rep->images = images;
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

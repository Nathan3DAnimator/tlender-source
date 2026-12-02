// The face solver of the video mocap (MC7, mocap_face.h): the tracked points onto a character's own face. Each point
// is bound to the character's surface (a triangle and its barycentric place on one of its meshes); the actor's motion
// (each point relative to the actor's neutral) is moved onto the character's neutral by the similarity between the two
// faces; a bounded Levenberg-Marquardt finds the character's parameters whose deformed surface puts the bound points
// there:
//  - shape keys (any key of the meshes, by name; ARKit-named keys can be pulled toward the tracker's values),
//  - face bones: each bone's location and rotation channels (bone space, the rotation as a rotation vector) where the
//    bone is not locked, inside its Limit Location / Rotation constraints or default limits, the skin deformed by the
//    meshes' weights exactly as the Armature modifier does (linear blend, weights normalized, keys first),
//  - controls: a faceboard's knobs (face_rig.h); the rig itself (its drivers and constraints) maps them to the bones
//    and keys, so their effect is measured through the scene.
// The eyes' bones can follow the tracked gaze directly (steadier than fitting the iris points).
#include "mocap_face.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "face_rig.h"
#include "mesh.h"
#include "meshpick.h"
#include "render.h"
#include "rig.h"
#include "scene.h"
#include "shapekey.h"

#define MFC_W 4 // bones per probe

typedef struct MfBone {
    int arm_bone, parent;  // parent: an MfBone, -1 the head (or a bone that does not move here)
    char name[TL_BONE_NAME_LEN];
    mat4 rest, rest_inv;
    bool free[6];          // location x y z, rotation x y z
    float lo[6], hi[6];
    int eye;               // 0 the right eye, 1 the left, -1 not an eye
} MfBone;

typedef struct MfKey {
    char name[TL_SHAPEKEY_NAME_LEN];
    int arkit;             // its ARKit index, -1
    int n;
    int mesh[MF_MAX_MESHES], key[MF_MAX_MESHES];
    float lo, hi;
} MfKey;

typedef struct MfCtrl {
    FaceGuiItem it;
    int axis;              // 0 x, 1 y
    float lo, hi;
    char name[48];
} MfCtrl;

typedef struct MfProbe {
    bool bound;
    int mesh;
    uint32_t v[3];
    float bary[3];
    vec3 rest;             // armature space
    int nb;
    int bone[MFC_W];       // MfBone
    float w[MFC_W];
    float w_static;        // the head and every bone that does not move here
} MfProbe;

typedef struct MfMeshRef {
    int obj, mesh;
    bool skinned;
    mat4 to_arm;           // object -> armature space
    int* group_bone;       // per vertex group: MfBone, -2 a deforming bone that stays, -1 not a deforming bone
    int group_count;
} MfMeshRef;

struct MfChar {
    Scene* s;
    int arm_obj, head;
    mat4 head_rest, arm_world, arm_inv;
    int mesh_count;
    MfMeshRef mesh[MF_MAX_MESHES];
    int bone_count;
    MfBone bone[MF_MAX_BONES];
    int key_count;
    MfKey key[MF_MAX_KEYS];
    int ctrl_count;
    MfCtrl ctrl[MF_MAX_CTRL];
    float ctrl_set[MF_MAX_CTRL][2]; // the knobs as last set in the scene
    bool ctrl_valid[MF_MAX_CTRL];
    MfProbe probe[MF_LM];
    float* koff;           // MF_LM * key_count * 3 (armature space)
    float face_size;
    // the actor against the character
    bool fitted;
    float s_ac, R_ac[9], t_ac[3];
    float neutral[MF_LM][3];
    vec3 center;           // the bound stable points' center (armature space)
    int kind;
};


// --- Matrices ---------------------------------------------------------------------------------------------------------
static mat4 rv_mat(const float r[3]) {
    float th = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    if (th < 1e-12f) return mat4_identity();
    return mat4_rot_axis(v3(r[0] / th, r[1] / th, r[2] / th), th);
}
static void mat_rv(mat4 m, float r[3]) {
    float q[4];
    m.m[12] = m.m[13] = m.m[14] = 0.0f;
    quat_from_mat4(m, q);
    quat_normalize(q);
    if (q[0] < 0.0f)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    float s = sqrtf(q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
    float th = 2.0f * atan2f(s, q[0]);
    float k = s > 1e-9f ? th / s : 2.0f;
    r[0] = q[1] * k, r[1] = q[2] * k, r[2] = q[3] * k;
}
static mat4 m4_from9(const float R[9], const float t[3]) { // row major 3x3 + t -> column major mat4
    mat4 m = mat4_identity();
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) m.m[j * 4 + i] = R[i * 3 + j];
    m.m[12] = t[0], m.m[13] = t[1], m.m[14] = t[2];
    return m;
}

static bool name_has_ci(const char* n, const char* part) {
    for (const char* p = n; *p; p++) {
        size_t k = 0;
        while (part[k] && p[k] && tolower((unsigned char)p[k]) == part[k]) k++;
        if (!part[k]) return true;
    }
    return false;
}

// --- Building the character -------------------------------------------------------------------------------------------
static int mfc_find_bone(const MfChar* c, int arm_bone) {
    for (int b = 0; b < c->bone_count; b++)
        if (c->bone[b].arm_bone == arm_bone) return b;
    return -1;
}

MfChar* mf_char_new(Scene* s, int arm_obj, const int* mesh_objs, int mesh_count, const char* head_bone, bool with_controls,
                    char* err, size_t cap) {
    MfChar* c = calloc(1, sizeof *c);
    if (!c) return snprintf(err, cap, "sem memória"), NULL;
    c->s = s;
    c->arm_obj = arm_obj;
    c->head = -1;
    c->arm_world = arm_obj >= 0 ? object_matrix(&s->objects[arm_obj]) : mat4_identity();
    if (!mat4_inverse(c->arm_world, &c->arm_inv)) c->arm_inv = mat4_identity();
    Armature* a = arm_obj >= 0 ? object_armature(s, &s->objects[arm_obj]) : NULL;
    if (a) armature_update(a);
    if (a) {
        if (head_bone && head_bone[0]) c->head = armature_find_bone(a, head_bone);
        for (int b = 0; c->head < 0 && b < a->bone_count; b++)
            if (name_has_ci(a->bones[b].name, "head") || name_has_ci(a->bones[b].name, "cabeca") || name_has_ci(a->bones[b].name, "cabeza"))
                c->head = b;
        if (c->head < 0) {
            mf_char_free(c);
            return snprintf(err, cap, "o rig não tem osso da cabeça"), NULL;
        }
        c->head_rest = a->bones[c->head].rest;
    } else {
        c->head_rest = mat4_identity();
    }
    // the meshes
    for (int i = 0; i < mesh_count && c->mesh_count < MF_MAX_MESHES; i++) {
        int o = mesh_objs[i];
        if (o < 0 || o >= s->object_count || s->objects[o].type != OBJ_MESH) continue;
        MfMeshRef* r = &c->mesh[c->mesh_count++];
        r->obj = o, r->mesh = s->objects[o].mesh;
        r->to_arm = mat4_mul(c->arm_inv, object_matrix(&s->objects[o]));
        r->skinned = a && s->objects[o].deform_modifier && s->objects[o].deform_armature == arm_obj;
    }
    if (c->mesh_count == 0) {
        mf_char_free(c);
        return snprintf(err, cap, "nenhuma malha do rosto"), NULL;
    }
    // the face bones: deforming bones under the head that some vertex of the meshes follows
    if (a) {
        bool* used = calloc((size_t)a->bone_count, sizeof(bool));
        for (int mi = 0; used && mi < c->mesh_count; mi++) {
            MfMeshRef* r = &c->mesh[mi];
            if (!r->skinned) continue;
            Mesh* m = &s->meshes[r->mesh];
            for (int g = 0; g < m->vgroup_count; g++) {
                int b = armature_find_bone(a, m->vgroups[g].name);
                if (b < 0 || b == c->head || !a->bones[b].deform || !armature_bone_is_ancestor(a, c->head, b)) continue;
                if (mesh_vgroup_vert_count(m, g) > 0) used[b] = true;
            }
        }
        // in depth order (parents first)
        for (int depth = 1; used && depth < 16; depth++)
            for (int b = 0; b < a->bone_count && c->bone_count < MF_MAX_BONES; b++) {
                if (!used[b]) continue;
                int d = 0;
                for (int q = a->bones[b].parent; q >= 0 && q != c->head && d < 64; q = a->bones[q].parent) d++;
                if (d + 1 != depth) continue;
                MfBone* fb = &c->bone[c->bone_count++];
                const Bone* bn = &a->bones[b];
                fb->arm_bone = b;
                snprintf(fb->name, sizeof fb->name, "%s", bn->name);
                fb->rest = bn->rest;
                if (!mat4_inverse(bn->rest, &fb->rest_inv)) fb->rest_inv = mat4_identity();
                fb->parent = -1;
                for (int q = bn->parent; q >= 0 && q != c->head; q = a->bones[q].parent) {
                    int k = mfc_find_bone(c, q);
                    if (k >= 0) {
                        fb->parent = k;
                        break;
                    }
                }
                fb->eye = -1;
                bool lid = name_has_ci(bn->name, "lid") || name_has_ci(bn->name, "palpebra") || name_has_ci(bn->name, "brow") ||
                           name_has_ci(bn->name, "sobrancelha") || name_has_ci(bn->name, "lash") || name_has_ci(bn->name, "ceja");
                if (!lid && (name_has_ci(bn->name, "eye") || name_has_ci(bn->name, "olho") || name_has_ci(bn->name, "ojo")))
                    fb->eye = mat4_mul_point(c->arm_world, bn->head).x - mat4_mul_point(c->arm_world, a->bones[c->head].head).x >= 0.0f ? 1 : 0;
                for (int k = 0; k < 3; k++) {
                    fb->free[k] = !bn->lock_loc[k];
                    fb->free[3 + k] = !bn->lock_rot[k];
                    fb->lo[k] = -0.025f, fb->hi[k] = 0.025f;
                    fb->lo[3 + k] = -0.9f, fb->hi[3 + k] = 0.9f;
                }
                for (int ci = 0; ci < bn->con_count; ci++) {
                    const BoneConstraint* k = &bn->cons[ci];
                    if (!k->enabled || (k->type != CON_LIMIT_LOCATION && k->type != CON_LIMIT_ROTATION)) continue;
                    int base = k->type == CON_LIMIT_LOCATION ? 0 : 3;
                    for (int ax = 0; ax < 3; ax++)
                        if (k->axis[ax]) fb->lo[base + ax] = k->min[ax], fb->hi[base + ax] = k->max[ax];
                }
            }
        free(used);
    }
    // vertex groups -> bones
    for (int mi = 0; mi < c->mesh_count; mi++) {
        MfMeshRef* r = &c->mesh[mi];
        Mesh* m = &s->meshes[r->mesh];
        r->group_count = m->vgroup_count;
        r->group_bone = malloc((size_t)(m->vgroup_count > 0 ? m->vgroup_count : 1) * sizeof(int));
        for (int g = 0; r->group_bone && g < m->vgroup_count; g++) {
            int b = a && r->skinned ? armature_find_bone(a, m->vgroups[g].name) : -1;
            r->group_bone[g] = b < 0 || !a->bones[b].deform ? -1 : (mfc_find_bone(c, b) >= 0 ? mfc_find_bone(c, b) : -2);
        }
    }
    // the keys, by name across the meshes
    for (int mi = 0; mi < c->mesh_count; mi++) {
        Mesh* m = &s->meshes[c->mesh[mi].mesh];
        if (!m->sk) continue;
        for (int k = 1; k < m->sk->count; k++) {
            const char* n = m->sk->keys[k].name;
            int found = -1;
            for (int q = 0; q < c->key_count; q++)
                if (strcmp(c->key[q].name, n) == 0) found = q;
            if (found < 0) {
                if (c->key_count >= MF_MAX_KEYS) continue;
                found = c->key_count++;
                MfKey* kk = &c->key[found];
                snprintf(kk->name, sizeof kk->name, "%s", n);
                kk->arkit = face_arkit_find(n);
                kk->lo = m->sk->keys[k].slider_min, kk->hi = m->sk->keys[k].slider_max;
                if (!(kk->hi > kk->lo)) kk->lo = 0.0f, kk->hi = 1.0f;
            }
            MfKey* kk = &c->key[found];
            if (kk->n < MF_MAX_MESHES) kk->mesh[kk->n] = mi, kk->key[kk->n] = k, kk->n++;
        }
    }
    // the controls
    if (with_controls && a) {
        FaceGuiItem items[64];
        int n = face_gui_build(a, items, 64);
        for (int i = 0; i < n; i++) {
            int axes = items[i].kind == FGUI_SLIDER ? 1 : 2;
            for (int ax = 0; ax < axes && c->ctrl_count < MF_MAX_CTRL; ax++) {
                MfCtrl* k = &c->ctrl[c->ctrl_count++];
                k->it = items[i];
                k->axis = ax;
                k->lo = items[i].kind == FGUI_SLIDER ? 0.0f : -1.0f, k->hi = 1.0f;
                snprintf(k->name, sizeof k->name, "%s.%c", items[i].bone, ax ? 'y' : 'x');
            }
        }
    }
    c->kind = (c->key_count > 0 ? MF_FACE_SHAPES : 0) | (c->bone_count > 0 ? MF_FACE_BONES : 0);
    c->koff = calloc((size_t)MF_LM * (c->key_count > 0 ? c->key_count : 1) * 3, sizeof(float));
    c->face_size = 0.09f;
    if (!c->koff) {
        mf_char_free(c);
        return snprintf(err, cap, "sem memória"), NULL;
    }
    return c;
}

void mf_char_free(MfChar* c) {
    if (!c) return;
    for (int i = 0; i < c->mesh_count; i++) free(c->mesh[i].group_bone);
    free(c->koff);
    free(c);
}

int mf_char_kind(const MfChar* c) { return c->kind; }
int mf_char_key_count(const MfChar* c) { return c->key_count; }
const char* mf_char_key_name(const MfChar* c, int k) { return k >= 0 && k < c->key_count ? c->key[k].name : ""; }
int mf_char_bone_count(const MfChar* c) { return c->bone_count; }
const char* mf_char_bone_name(const MfChar* c, int b) { return b >= 0 && b < c->bone_count ? c->bone[b].name : ""; }
const char* mf_char_head_name(const MfChar* c) {
    Armature* a = c->arm_obj >= 0 ? object_armature(c->s, &c->s->objects[c->arm_obj]) : NULL;
    return a && c->head >= 0 ? a->bones[c->head].name : "";
}
int mf_char_ctrl_count(const MfChar* c) { return c->ctrl_count; }
const char* mf_char_ctrl_name(const MfChar* c, int i) { return i >= 0 && i < c->ctrl_count ? c->ctrl[i].name : ""; }

void mf_char_summary(const MfChar* c, char* out, size_t cap) {
    int ch = 0, ark = 0;
    for (int b = 0; b < c->bone_count; b++)
        for (int k = 0; k < 6; k++) ch += c->bone[b].free[k];
    for (int k = 0; k < c->key_count; k++) ark += c->key[k].arkit >= 0;
    snprintf(out, cap, "%d shape keys (%d ARKit), %d ossos do rosto (%d canais livres), %d controles", c->key_count, ark, c->bone_count, ch,
             c->ctrl_count);
}

// --- Binding ----------------------------------------------------------------------------------------------------------
// The triangles of a mesh: face f's fan (0, i, i + 1).
static vec3 mfc_vert(const MfChar* c, int mi, uint32_t v) {
    const Mesh* m = &c->s->meshes[c->mesh[mi].mesh];
    return mat4_mul_point(c->mesh[mi].to_arm, m->co[v]);
}

// The probe's weights and key offsets from its triangle.
static void mfc_probe_fill(MfChar* c, int i) {
    MfProbe* p = &c->probe[i];
    const MfMeshRef* r = &c->mesh[p->mesh];
    const Mesh* m = &c->s->meshes[r->mesh];
    p->rest = v3(0, 0, 0);
    for (int k = 0; k < 3; k++) p->rest = v3_add(p->rest, v3_scale(mfc_vert(c, p->mesh, p->v[k]), p->bary[k]));
    // weights: per vertex normalized over the deforming groups, then mixed by the barycentric weights
    float acc[MF_MAX_BONES + 1];
    memset(acc, 0, sizeof acc);
    for (int k = 0; k < 3; k++) {
        float wv[MF_MAX_BONES + 1];
        memset(wv, 0, sizeof wv);
        float sum = 0.0f;
        for (int g = 0; g < r->group_count; g++) {
            if (r->group_bone[g] == -1) continue;
            float w = mesh_weight(m, g, p->v[k]);
            if (w <= 0.0f) continue;
            sum += w;
            if (r->group_bone[g] >= 0) wv[r->group_bone[g]] += w;
            else wv[MF_MAX_BONES] += w;
        }
        if (!r->skinned || sum <= 1e-4f) wv[MF_MAX_BONES] = 1.0f, sum = 1.0f; // stays (with the head)
        for (int b = 0; b <= MF_MAX_BONES; b++) acc[b] += p->bary[k] * wv[b] / sum;
    }
    p->nb = 0;
    p->w_static = acc[MF_MAX_BONES];
    for (int n = 0; n < MFC_W; n++) {
        int best = -1;
        for (int b = 0; b < c->bone_count; b++)
            if (acc[b] > 1e-4f && (best < 0 || acc[b] > acc[best])) best = b;
        if (best < 0) break;
        p->bone[p->nb] = best, p->w[p->nb] = acc[best], p->nb++;
        acc[best] = 0.0f;
    }
    for (int b = 0; b < c->bone_count; b++) p->w_static += acc[b]; // beyond the 4 largest: stays
    p->bound = true;
}

// The keys' offsets at every bound point (armature space): value 1 of a key moves the point by (key - its relative key).
static void mfc_fill_keys(MfChar* c) {
    memset(c->koff, 0, (size_t)MF_LM * (c->key_count > 0 ? c->key_count : 1) * 3 * sizeof(float));
    for (int mi = 0; mi < c->mesh_count; mi++) {
        const Mesh* m = &c->s->meshes[c->mesh[mi].mesh];
        if (!m->sk) continue;
        vec3* a = malloc((size_t)m->vert_count * sizeof(vec3));
        vec3* b = malloc((size_t)m->vert_count * sizeof(vec3));
        for (int k = 0; a && b && k < c->key_count; k++) {
            const MfKey* kk = &c->key[k];
            for (int q = 0; q < kk->n; q++) {
                if (kk->mesh[q] != mi) continue;
                int key = kk->key[q], rel = m->sk->keys[key].relative;
                if (rel < 0 || rel >= m->sk->count) rel = 0;
                shapekey_offsets(m, key, a);
                shapekey_offsets(m, rel, b);
                for (int i = 0; i < MF_LM; i++) {
                    const MfProbe* p = &c->probe[i];
                    if (!p->bound || p->mesh != mi) continue;
                    vec3 d = v3(0, 0, 0);
                    for (int t = 0; t < 3; t++) d = v3_add(d, v3_scale(v3_sub(a[p->v[t]], b[p->v[t]]), p->bary[t]));
                    d = mat4_mul_dir(c->mesh[mi].to_arm, d);
                    float* o = &c->koff[((size_t)i * c->key_count + k) * 3];
                    o[0] = d.x, o[1] = d.y, o[2] = d.z;
                }
            }
        }
        free(a), free(b);
    }
}

// Closest point on triangle abc to p (Ericson): barycentric weights.
static void mfc_closest(vec3 p, vec3 a, vec3 b, vec3 cc, float* u, float* v, float* w) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(cc, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) { *u = 1, *v = 0, *w = 0; return; }
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) { *u = 0, *v = 1, *w = 0; return; }
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) { float t = d1 / (d1 - d3); *u = 1 - t, *v = t, *w = 0; return; }
    vec3 cp = v3_sub(p, cc);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) { *u = 0, *v = 0, *w = 1; return; }
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) { float t = d2 / (d2 - d6); *u = 1 - t, *v = 0, *w = t; return; }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0) { float t = (d4 - d3) / ((d4 - d3) + (d5 - d6)); *u = 0, *v = 1 - t, *w = t; return; }
    float den = 1.0f / (va + vb + vc);
    *v = vb * den, *w = vc * den, *u = 1 - *v - *w;
}

// The mesh an iris rim point must be bound to: its center's (468 / 473), -1 for any other point.
static int mfc_iris_mesh(const MfChar* c, int i) {
    int center = i > MF_P_IRIS_A && i < MF_P_IRIS_B ? MF_P_IRIS_A : (i > MF_P_IRIS_B && i < MF_LM ? MF_P_IRIS_B : -1);
    return center >= 0 && c->probe[center].bound ? c->probe[center].mesh : -1;
}
// The eyes' corners and the lids' points are skin: never on a mesh an iris is on (the eyeball under the lid is close).
static bool mfc_skin_point(int i) {
    static const int k[] = { 33, 133, 263, 362, 7, 163, 144, 145, 153, 154, 155, 173, 157, 158, 159, 160, 161, 246, 249, 390, 373,
                             374, 380, 381, 382, 398, 384, 385, 386, 387, 388, 466 };
    for (size_t q = 0; q < sizeof k / sizeof k[0]; q++)
        if (k[q] == i) return true;
    return false;
}
static bool mfc_mesh_allowed(const MfChar* c, int i, int mi) {
    int only = mfc_iris_mesh(c, i);
    if (only >= 0) return mi == only;
    if (mfc_skin_point(i))
        for (int e = 0; e < 2; e++) {
            int ctr = e ? MF_P_IRIS_B : MF_P_IRIS_A;
            if (c->probe[ctr].bound && c->probe[ctr].mesh == mi) return false;
        }
    return true;
}

// Binds point i to the nearest surface point of p on the meshes it may be on: per mesh its nearest vertex, then the
// faces around it (a point near two meshes, the lid over the eyeball, takes the nearer surface, not the nearer vertex).
static bool mfc_bind_nearest(MfChar* c, int i, vec3 p) {
    MfProbe* pr = &c->probe[i];
    float best = 1e30f;
    for (int mi = 0; mi < c->mesh_count; mi++) {
        if (!mfc_mesh_allowed(c, i, mi)) continue;
        Mesh* m = &c->s->meshes[c->mesh[mi].mesh];
        uint32_t bv = 0;
        float bd = 1e30f;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 d = v3_sub(mfc_vert(c, mi, v), p);
            float dd = v3_dot(d, d);
            if (dd < bd) bd = dd, bv = v;
        }
        if (bd > 1e29f) continue;
        const MeshAdjacency* adj = mesh_adjacency(m);
        for (uint32_t k = adj ? adj->start[bv] : 0; adj && k < adj->start[bv + 1]; k++) {
            uint32_t f = adj->face[k];
            uint32_t fs = m->face_start[f], fn = m->face_size[f];
            for (uint32_t t = 1; t + 1 < fn; t++) {
                uint32_t vi[3] = { m->loops[fs], m->loops[fs + t], m->loops[fs + t + 1] };
                vec3 a = mfc_vert(c, mi, vi[0]), b = mfc_vert(c, mi, vi[1]), cc = mfc_vert(c, mi, vi[2]);
                float u, v, w;
                mfc_closest(p, a, b, cc, &u, &v, &w);
                vec3 q = v3_add(v3_add(v3_scale(a, u), v3_scale(b, v)), v3_scale(cc, w));
                float dd = v3_dot(v3_sub(q, p), v3_sub(q, p));
                if (dd < best) {
                    best = dd;
                    pr->mesh = mi;
                    memcpy(pr->v, vi, sizeof vi);
                    pr->bary[0] = u, pr->bary[1] = v, pr->bary[2] = w;
                }
            }
        }
    }
    if (best > 1e29f) return false;
    mfc_probe_fill(c, i);
    return true;
}

int mf_char_bind_points(MfChar* c, const vec3* pts, const bool* use) {
    int n = 0;
    for (int i = 0; i < MF_LM; i++) c->probe[i].bound = false;
    // the iris centers first (the rims and the skin points look at their meshes)
    static const int first[2] = { MF_P_IRIS_A, MF_P_IRIS_B };
    for (int e = 0; e < 2; e++)
        if ((!use || use[first[e]]) && mfc_bind_nearest(c, first[e], pts[first[e]])) n++;
    for (int i = 0; i < MF_LM; i++) {
        if ((use && !use[i]) || i == MF_P_IRIS_A || i == MF_P_IRIS_B) continue;
        if (mfc_bind_nearest(c, i, pts[i])) n++;
    }
    mfc_fill_keys(c);
    return n;
}

int mf_char_bind_rays(MfChar* c, const RenderCamera* cam, const float (*lm)[3], const bool* use) {
    int n = 0;
    for (int i = 0; i < MF_LM; i++) c->probe[i].bound = false;
    // the iris centers first (the rims and the skin points look at their meshes)
    static const int order0[2] = { MF_P_IRIS_A, MF_P_IRIS_B };
    for (int step = 0; step < MF_LM + 2; step++) {
        int i = step < 2 ? order0[step] : step - 2;
        if (step >= 2 && (i == MF_P_IRIS_A || i == MF_P_IRIS_B)) continue;
        if (use && !use[i]) continue;
        float sx = lm[i][0] / (float)cam->width * 2.0f - 1.0f, sy = 1.0f - lm[i][1] / (float)cam->height * 2.0f;
        vec3 dir = v3_norm(v3_add(cam->fwd, v3_add(v3_scale(cam->right, sx * cam->half_w), v3_scale(cam->up, sy * cam->half_h))));
        vec3 org = mat4_mul_point(c->arm_inv, cam->pos);
        dir = v3_norm(mat4_mul_dir(c->arm_inv, dir));
        float best = 1e30f;
        MfProbe* pr = &c->probe[i];
        bool rim = mfc_iris_mesh(c, i) >= 0;
        for (int mi = 0; mi < c->mesh_count; mi++) {
            if (rim && !mfc_mesh_allowed(c, i, mi)) continue; // an iris rim under a lid: the ray goes on to the eyeball
            const Mesh* m = &c->s->meshes[c->mesh[mi].mesh];
            for (uint32_t f = 0; f < m->face_count; f++) {
                uint32_t fs = m->face_start[f], fn = m->face_size[f];
                for (uint32_t t = 1; t + 1 < fn; t++) {
                    uint32_t vi[3] = { m->loops[fs], m->loops[fs + t], m->loops[fs + t + 1] };
                    vec3 a = mfc_vert(c, mi, vi[0]), b = mfc_vert(c, mi, vi[1]), cc = mfc_vert(c, mi, vi[2]);
                    // Moller-Trumbore
                    vec3 e1 = v3_sub(b, a), e2 = v3_sub(cc, a), pv = v3_cross(dir, e2);
                    float det = v3_dot(e1, pv);
                    if (fabsf(det) < 1e-12f) continue;
                    float inv = 1.0f / det;
                    vec3 tv = v3_sub(org, a);
                    float u = v3_dot(tv, pv) * inv;
                    if (u < 0.0f || u > 1.0f) continue;
                    vec3 qv = v3_cross(tv, e1);
                    float v = v3_dot(dir, qv) * inv;
                    if (v < 0.0f || u + v > 1.0f) continue;
                    float tt = v3_dot(e2, qv) * inv;
                    if (tt <= 1e-4f || tt >= best) continue;
                    best = tt;
                    pr->mesh = mi;
                    memcpy(pr->v, vi, sizeof vi);
                    pr->bary[0] = 1.0f - u - v, pr->bary[1] = u, pr->bary[2] = v;
                }
            }
        }
        if (best < 1e29f && !mfc_mesh_allowed(c, i, pr->mesh)) {
            // the ray met a mesh this point may not be on (an eye corner seen on the eyeball, an iris rim on a lid): the
            // nearest allowed surface to where it met
            vec3 hit = v3_add(org, v3_scale(dir, best));
            if (mfc_bind_nearest(c, i, hit)) n++;
            continue;
        }
        if (best < 1e29f) {
            mfc_probe_fill(c, i);
            n++;
        }
    }
    mfc_fill_keys(c);
    return n;
}

bool mf_char_bound(const MfChar* c, int i, vec3* p) {
    if (i < 0 || i >= MF_LM || !c->probe[i].bound) return false;
    *p = c->probe[i].rest;
    return true;
}

bool mf_char_fit_actor(MfChar* c, const MfActor* a) {
    const int* st = NULL;
    int ns = mf_stable_points(&st);
    float A[MF_LM][3], B[MF_LM][3];
    int n = 0;
    for (int k = 0; k < ns; k++) {
        int i = st[k];
        if (!c->probe[i].bound) continue;
        memcpy(A[n], a->neutral[i], sizeof A[n]);
        B[n][0] = c->probe[i].rest.x, B[n][1] = c->probe[i].rest.y, B[n][2] = c->probe[i].rest.z;
        n++;
    }
    if (n < 6) { // too few stable points bound: all of them
        n = 0;
        for (int i = 0; i < MF_LM; i++)
            if (c->probe[i].bound) {
                memcpy(A[n], a->neutral[i], sizeof A[n]);
                B[n][0] = c->probe[i].rest.x, B[n][1] = c->probe[i].rest.y, B[n][2] = c->probe[i].rest.z;
                n++;
            }
    }
    if (n < 4) return false;
    // the similarity (Horn) lives in mocap_face.c: reached through a tiny wrapper
    mf_similarity_pub((const float (*)[3])A, (const float (*)[3])B, NULL, n, true, c->R_ac, &c->s_ac, c->t_ac);
    memcpy(c->neutral, a->neutral, sizeof c->neutral);
    vec3 ctr = v3(0, 0, 0);
    for (int k = 0; k < n; k++) ctr = v3_add(ctr, v3(B[k][0], B[k][1], B[k][2]));
    c->center = v3_scale(ctr, 1.0f / (float)n);
    vec3 e0, e1;
    c->face_size = mf_char_bound(c, MF_P_EYE_R_OUT, &e0) && mf_char_bound(c, MF_P_EYE_L_OUT, &e1) ? v3_len(v3_sub(e1, e0)) : 0.09f * c->s_ac;
    if (c->face_size < 1e-3f) c->face_size = 0.09f;
    c->fitted = true;
    return true;
}

// --- The model ----------------------------------------------------------------------------------------------------------
void mf_pose_rest(const MfChar* c, MfPose* p) {
    memset(p, 0, sizeof *p);
    for (int k = 0; k < c->key_count; k++) p->key[k] = fmaxf(c->key[k].lo, fminf(c->key[k].hi, 0.0f));
    for (int i = 0; i < c->ctrl_count; i++) p->ctrl[i] = fmaxf(c->ctrl[i].lo, 0.0f);
    mat4 I = mat4_identity();
    memcpy(p->head, I.m, sizeof p->head);
}

// Each face bone's deformation (armature space, the head at rest) from the channels.
static void mfc_bone_mats(const MfChar* c, const float (*loc)[3], const float (*rot)[3], mat4* D) {
    for (int b = 0; b < c->bone_count; b++) {
        const MfBone* fb = &c->bone[b];
        mat4 L = mat4_mul(mat4_translate(v3(loc[b][0], loc[b][1], loc[b][2])), rv_mat(rot[b]));
        mat4 Dp = fb->parent >= 0 ? D[fb->parent] : mat4_identity();
        D[b] = mat4_mul(Dp, mat4_mul(fb->rest, mat4_mul(L, fb->rest_inv)));
    }
}

static vec3 mfc_probe_pos(const MfChar* c, int i, const float* key, const mat4* D) {
    const MfProbe* p = &c->probe[i];
    vec3 q = p->rest;
    const float* o = &c->koff[(size_t)i * c->key_count * 3];
    for (int k = 0; k < c->key_count; k++)
        if (key[k] != 0.0f) q = v3_add(q, v3(o[k * 3] * key[k], o[k * 3 + 1] * key[k], o[k * 3 + 2] * key[k]));
    vec3 r = v3_scale(q, p->w_static);
    for (int j = 0; j < p->nb; j++) r = v3_add(r, v3_scale(mat4_mul_point(D[p->bone[j]], q), p->w[j]));
    return r;
}

void mf_char_eval_points(const MfChar* c, const MfPose* pose, vec3* out) {
    mat4 D[MF_MAX_BONES];
    mfc_bone_mats(c, (const float (*)[3])pose->loc, (const float (*)[3])pose->rot, D);
    for (int i = 0; i < MF_LM; i++) out[i] = c->probe[i].bound ? mfc_probe_pos(c, i, pose->key, D) : v3(0, 0, 0);
}

// --- Controls through the scene -------------------------------------------------------------------------------------
// Sets the knobs (an item only when its knob moved since the last time) and reads what the rig made of them: the face
// bones' channels and the keys' values.
static void mfc_ctrl_eval(MfChar* c, const float* ctrl, float* key, float (*loc)[3], float (*rot)[3]) {
    Scene* s = c->s;
    for (int i = 0; i < c->ctrl_count; i++) {
        if (c->ctrl[i].axis != 0) continue; // an item once: its x entry (sliders have only that)
        float x = ctrl[i], y = 0.0f;
        for (int j = 0; j < c->ctrl_count; j++)
            if (j != i && c->ctrl[j].axis == 1 && strcmp(c->ctrl[j].it.bone, c->ctrl[i].it.bone) == 0 &&
                strcmp(c->ctrl[j].it.prop, c->ctrl[i].it.prop) == 0)
                y = ctrl[j];
        if (c->ctrl_valid[i] && c->ctrl_set[i][0] == x && c->ctrl_set[i][1] == y) continue;
        face_gui_set(s, c->arm_obj, &c->ctrl[i].it, x, y);
        c->ctrl_set[i][0] = x, c->ctrl_set[i][1] = y, c->ctrl_valid[i] = true;
    }
    Armature* a = object_armature(s, &s->objects[c->arm_obj]);
    for (int b = 0; a && b < c->bone_count; b++) {
        const Bone* bn = &a->bones[c->bone[b].arm_bone];
        mat4 L = armature_pose_to_local(a, c->bone[b].arm_bone, bn->pose);
        loc[b][0] = L.m[12], loc[b][1] = L.m[13], loc[b][2] = L.m[14];
        mat_rv(L, rot[b]);
    }
    for (int k = 0; k < c->key_count; k++) {
        const MfKey* kk = &c->key[k];
        const Mesh* m = &s->meshes[c->mesh[kk->mesh[0]].mesh];
        key[k] = m->sk ? m->sk->keys[kk->key[0]].value : 0.0f;
    }
}

// --- The solve --------------------------------------------------------------------------------------------------------
void mf_solve_defaults(MfSolveOptions* o) {
    memset(o, 0, sizeof *o);
    o->iterations = 8;
    o->w_depth = 0.25f;
    o->w_prior = 0.5f;
    o->w_reg = 0.02f;
    o->w_temporal = 0.02f;
    o->eyes_from_gaze = true;
}

typedef struct MfcParam {
    int kind; // 0 key, 1 bone channel, 2 control
    int index, ch;
    float lo, hi, scale; // scale: the residual unit per parameter unit (regularization)
} MfcParam;

typedef struct MfcProblem {
    MfChar* c;
    const MfSolveOptions* o;
    int np;
    MfcParam par[MF_MAX_KEYS + MF_MAX_BONES * 6 + MF_MAX_CTRL];
    int active[MF_LM], na;
    vec3 target[MF_LM];
    float wx, wy, wz;
    float prior[MF_MAX_KEYS];
    bool has_prior;
    float prev[MF_MAX_KEYS + MF_MAX_BONES * 6 + MF_MAX_CTRL];
    // the fixed part of the pose (locked channels, the eyes' gaze)
    MfPose base;
} MfcProblem;

static void mfc_unpack(const MfcProblem* P, const float* x, MfPose* pose) {
    *pose = P->base;
    for (int i = 0; i < P->np; i++) {
        const MfcParam* p = &P->par[i];
        if (p->kind == 0) pose->key[p->index] = x[i];
        else if (p->kind == 1) {
            if (p->ch < 3) pose->loc[p->index][p->ch] = x[i];
            else pose->rot[p->index][p->ch - 3] = x[i];
        } else pose->ctrl[p->index] = x[i];
    }
}

// The bound points' residuals (mm) for a pose: model - target, weighted per axis of the character's head.
static void mfc_point_res(const MfcProblem* P, const MfPose* pose, float* r) {
    mat4 D[MF_MAX_BONES];
    mfc_bone_mats(P->c, (const float (*)[3])pose->loc, (const float (*)[3])pose->rot, D);
    for (int a = 0; a < P->na; a++) {
        int i = P->active[a];
        vec3 q = mfc_probe_pos(P->c, i, pose->key, D);
        vec3 d = v3_scale(v3_sub(q, P->target[i]), 1000.0f);
        r[a * 3] = d.x * P->wx, r[a * 3 + 1] = d.y * P->wy, r[a * 3 + 2] = d.z * P->wz;
    }
}

static int mfc_nres(const MfcProblem* P) { return P->na * 3 + P->np * 2 + (P->has_prior ? P->np : 0); }

// The pose of the parameters x (the controls through the scene's rig).
static void mfc_pose_of(MfcProblem* P, const float* x, MfPose* pose) {
    mfc_unpack(P, x, pose);
    if (P->np > 0 && P->par[0].kind == 2) {
        float key[MF_MAX_KEYS], loc[MF_MAX_BONES][3], rot[MF_MAX_BONES][3];
        mfc_ctrl_eval(P->c, pose->ctrl, key, loc, rot);
        memcpy(pose->key, key, sizeof(float) * P->c->key_count);
        memcpy(pose->loc, loc, sizeof(float) * 3 * P->c->bone_count);
        memcpy(pose->rot, rot, sizeof(float) * 3 * P->c->bone_count);
    }
}

// All residuals: points, regularization (toward rest), temporal (toward the last frame), the prior on ARKit keys.
static double mfc_residuals(MfcProblem* P, const float* x, float* r) {
    MfPose pose;
    mfc_pose_of(P, x, &pose);
    mfc_point_res(P, &pose, r);
    int k = P->na * 3;
    float sr = sqrtf(P->o->w_reg), st = sqrtf(P->o->w_temporal), sp = sqrtf(P->o->w_prior);
    for (int i = 0; i < P->np; i++) r[k++] = sr * P->par[i].scale * x[i];
    for (int i = 0; i < P->np; i++) r[k++] = st * P->par[i].scale * (x[i] - P->prev[i]);
    if (P->has_prior)
        for (int i = 0; i < P->np; i++) {
            const MfcParam* p = &P->par[i];
            bool ark = p->kind == 0 && P->c->key[p->index].arkit >= 0;
            r[k++] = ark ? sp * p->scale * (x[i] - P->prior[p->index]) : 0.0f;
        }
    double e = 0.0;
    for (int i = 0; i < k; i++) e += (double)r[i] * r[i];
    return 0.5 * e;
}

// Solves A x = b for a symmetric positive definite A (n x n, row major), in place (Cholesky). False when not.
static bool mfc_cholesky(double* A, double* b, int n) {
    for (int j = 0; j < n; j++) {
        double s = A[j * n + j];
        for (int k = 0; k < j; k++) s -= A[j * n + k] * A[j * n + k];
        if (s <= 1e-18) return false;
        double d = sqrt(s);
        A[j * n + j] = d;
        for (int i = j + 1; i < n; i++) {
            double t = A[i * n + j];
            for (int k = 0; k < j; k++) t -= A[i * n + k] * A[j * n + k];
            A[i * n + j] = t / d;
        }
    }
    for (int i = 0; i < n; i++) {
        double t = b[i];
        for (int k = 0; k < i; k++) t -= A[i * n + k] * b[k];
        b[i] = t / A[i * n + i];
    }
    for (int i = n - 1; i >= 0; i--) {
        double t = b[i];
        for (int k = i + 1; k < n; k++) t -= A[k * n + i] * b[k];
        b[i] = t / A[i * n + i];
    }
    return true;
}

// The Jacobian of the residuals: the keys' columns exact (the points are linear in them: each key's offset moved by
// the bones that deform the point), the bones' and controls' by forward differences of the points only; the
// regularization rows are diagonal.
static void mfc_jacobian(MfcProblem* P, const float* x, const float* r0, float* J, int nr) {
    int n = P->np, na = P->na;
    memset(J, 0, (size_t)nr * n * sizeof(float));
    float sr = sqrtf(P->o->w_reg), st = sqrtf(P->o->w_temporal), sp = sqrtf(P->o->w_prior);
    for (int i = 0; i < n; i++) {
        J[(size_t)(na * 3 + i) * n + i] = sr * P->par[i].scale;
        J[(size_t)(na * 3 + n + i) * n + i] = st * P->par[i].scale;
        if (P->has_prior && P->par[i].kind == 0 && P->c->key[P->par[i].index].arkit >= 0)
            J[(size_t)(na * 3 + 2 * n + i) * n + i] = sp * P->par[i].scale;
    }
    MfPose pose;
    mfc_pose_of(P, x, &pose);
    bool direct = n > 0 && P->par[0].kind != 2;
    if (direct) {
        mat4 D[MF_MAX_BONES];
        mfc_bone_mats(P->c, (const float (*)[3])pose.loc, (const float (*)[3])pose.rot, D);
        float wv[3] = { P->wx, P->wy, P->wz };
        for (int a = 0; a < na; a++) {
            const MfProbe* p = &P->c->probe[P->active[a]];
            const float* off = &P->c->koff[(size_t)P->active[a] * P->c->key_count * 3];
            for (int j = 0; j < n; j++) {
                if (P->par[j].kind != 0) continue;
                const float* o = &off[P->par[j].index * 3];
                if (o[0] == 0.0f && o[1] == 0.0f && o[2] == 0.0f) continue;
                vec3 ov = v3(o[0], o[1], o[2]), d = v3_scale(ov, p->w_static);
                for (int q = 0; q < p->nb; q++) d = v3_add(d, v3_scale(mat4_mul_dir(D[p->bone[q]], ov), p->w[q]));
                J[(size_t)(a * 3) * n + j] = 1000.0f * d.x * wv[0];
                J[(size_t)(a * 3 + 1) * n + j] = 1000.0f * d.y * wv[1];
                J[(size_t)(a * 3 + 2) * n + j] = 1000.0f * d.z * wv[2];
            }
        }
    }
    float xx[MF_MAX_KEYS + MF_MAX_BONES * 6 + MF_MAX_CTRL];
    memcpy(xx, x, sizeof(float) * n);
    float* r = malloc((size_t)na * 3 * sizeof(float));
    if (!r) return;
    for (int j = 0; j < n; j++) {
        const MfcParam* p = &P->par[j];
        if (direct && p->kind == 0) continue;
        float h = p->kind == 1 && p->ch < 3 ? 2e-5f : (p->kind == 2 ? 2e-3f : 1e-3f);
        if (xx[j] + h > p->hi) h = -h;
        xx[j] = x[j] + h;
        MfPose pp;
        mfc_pose_of(P, xx, &pp);
        mfc_point_res(P, &pp, r);
        xx[j] = x[j];
        for (int i = 0; i < na * 3; i++) J[(size_t)i * n + j] = (r[i] - r0[i]) / h;
    }
    free(r);
}

static void mfc_lm(MfcProblem* P, float* x, int iters, int* used) {
    int n = P->np, nr = mfc_nres(P);
    float* r = malloc((size_t)nr * sizeof(float));
    float* rn = malloc((size_t)nr * sizeof(float));
    float* J = malloc((size_t)nr * n * sizeof(float));
    double* H = malloc((size_t)n * n * sizeof(double));
    double* A = malloc((size_t)n * n * sizeof(double));
    double* g = malloc((size_t)n * sizeof(double));
    double* b = malloc((size_t)n * sizeof(double));
    int* idx = malloc((size_t)n * sizeof(int));
    float* xn = malloc((size_t)n * sizeof(float));
    *used = 0;
    if (!r || !rn || !J || !H || !A || !g || !b || !idx || !xn) goto done;
    double cost = mfc_residuals(P, x, r), lambda = 1e-3;
    for (int it = 0; it < iters; it++) {
        mfc_jacobian(P, x, r, J, nr);
        // gradient and Gauss-Newton matrix (J is sparse: skip zero entries)
        memset(H, 0, (size_t)n * n * sizeof(double));
        memset(g, 0, (size_t)n * sizeof(double));
        for (int k = 0; k < nr; k++) {
            const float* row = &J[(size_t)k * n];
            for (int i = 0; i < n; i++) {
                float ji = row[i];
                if (ji == 0.0f) continue;
                g[i] += (double)ji * r[k];
                double* hi = &H[(size_t)i * n];
                for (int j = 0; j <= i; j++) hi[j] += (double)ji * row[j];
            }
        }
        for (int i = 0; i < n; i++)
            for (int j = 0; j < i; j++) H[(size_t)j * n + i] = H[(size_t)i * n + j];
        // the free variables: not held at a bound by the gradient
        int m = 0;
        for (int i = 0; i < n; i++) {
            const MfcParam* p = &P->par[i];
            float eps = 1e-6f * (p->hi - p->lo);
            if ((x[i] <= p->lo + eps && g[i] > 0.0) || (x[i] >= p->hi - eps && g[i] < 0.0)) continue;
            idx[m++] = i;
        }
        if (m == 0) break;
        bool improved = false;
        for (int tries = 0; tries < 8 && !improved; tries++) {
            for (int a = 0; a < m; a++) {
                for (int c2 = 0; c2 < m; c2++) A[a * m + c2] = H[(size_t)idx[a] * n + idx[c2]];
                A[a * m + a] += lambda * (H[(size_t)idx[a] * n + idx[a]] + 1e-9);
                b[a] = -g[idx[a]];
            }
            if (!mfc_cholesky(A, b, m)) {
                lambda *= 10.0;
                continue;
            }
            memcpy(xn, x, sizeof(float) * n);
            for (int a = 0; a < m; a++) {
                const MfcParam* p = &P->par[idx[a]];
                xn[idx[a]] = fmaxf(p->lo, fminf(p->hi, x[idx[a]] + (float)b[a]));
            }
            double c2 = mfc_residuals(P, xn, rn);
            if (c2 < cost) {
                bool small = cost - c2 < 1e-6 * cost;
                cost = c2;
                memcpy(x, xn, sizeof(float) * n);
                memcpy(r, rn, sizeof(float) * nr);
                lambda = fmax(lambda * 0.3, 1e-7);
                improved = true;
                if (small) it = iters;
            } else {
                lambda *= 10.0;
            }
        }
        (*used)++;
        if (!improved) break;
    }
done:
    free(r), free(rn), free(J), free(H), free(A), free(g), free(b), free(idx), free(xn);
}

// The head's world matrix from the tracked pose (camera -> world) and the actor -> character similarity.
static mat4 mfc_head_world(const MfChar* c, const MfFrame* f, const float cam_to_world[16]) {
    mat4 Cw = mat4_identity();
    if (cam_to_world) memcpy(Cw.m, cam_to_world, sizeof Cw.m);
    // Rg = Cw.R * R * R_ac^T
    float Rt[9];
    for (int i = 0; i < 3; i++)
        for (int j = 0; j < 3; j++) Rt[i * 3 + j] = c->R_ac[j * 3 + i];
    float zero[3] = { 0, 0, 0 };
    mat4 Rhead = m4_from9(f->R, zero), Rac_t = m4_from9(Rt, zero);
    mat4 Rg = mat4_mul(Cw, mat4_mul(Rhead, Rac_t));
    Rg.m[12] = Rg.m[13] = Rg.m[14] = 0.0f;
    // the center: the character's center back in the actor's head space, through the camera
    vec3 xc = mat4_mul_dir(Rac_t, v3_scale(v3_sub(c->center, v3(c->t_ac[0], c->t_ac[1], c->t_ac[2])), 1.0f / c->s_ac));
    vec3 pc = v3_add(mat4_mul_dir(Rhead, xc), v3(f->T[0], f->T[1], f->T[2]));
    vec3 wc = mat4_mul_point(Cw, pc);
    vec3 t = v3_sub(wc, mat4_mul_dir(Rg, c->center));
    Rg.m[12] = t.x, Rg.m[13] = t.y, Rg.m[14] = t.z;
    return Rg; // world <- armature space at rest, for the face (the armature's own placement included below)
}

bool mf_solve(MfChar* c, const MfFrame* f, const float cam_to_world[16], const MfSolveOptions* o, MfPose* pose) {
    if (!c->fitted || !f->ok) return false;
    MfcProblem* P = calloc(1, sizeof *P);
    if (!P) return false;
    P->c = c, P->o = o;
    bool controls = o->controls && c->ctrl_count > 0;
    bool gaze_eyes = o->eyes_from_gaze && !controls;
    P->wx = P->wz = 1.0f, P->wy = sqrtf(fmaxf(o->w_depth, 0.0f));
    // targets: the character's neutral + the actor's motion, moved by the similarity
    for (int i = 0; i < MF_LM; i++) {
        if (!c->probe[i].bound) continue;
        float d[3] = { f->lm[i][0] - c->neutral[i][0], f->lm[i][1] - c->neutral[i][1], f->lm[i][2] - c->neutral[i][2] }, rd[3];
        rd[0] = c->R_ac[0] * d[0] + c->R_ac[1] * d[1] + c->R_ac[2] * d[2];
        rd[1] = c->R_ac[3] * d[0] + c->R_ac[4] * d[1] + c->R_ac[5] * d[2];
        rd[2] = c->R_ac[6] * d[0] + c->R_ac[7] * d[1] + c->R_ac[8] * d[2];
        P->target[i] = v3_add(c->probe[i].rest, v3_scale(v3(rd[0], rd[1], rd[2]), c->s_ac));
        bool iris = i >= 468;
        bool eye_bone = false;
        for (int j = 0; j < c->probe[i].nb; j++) eye_bone |= c->bone[c->probe[i].bone[j]].eye >= 0 && c->probe[i].w[j] > 0.5f;
        if (gaze_eyes && (iris || eye_bone)) continue;
        P->active[P->na++] = i;
    }
    // the base pose: the last answer (locked channels and keys stay at rest), the eyes from the gaze
    mf_pose_rest(c, &P->base);
    if (gaze_eyes)
        for (int b = 0; b < c->bone_count; b++) {
            const MfBone* fb = &c->bone[b];
            if (fb->eye < 0) continue;
            float yaw = f->gaze[fb->eye][0], pitch = f->gaze[fb->eye][1];
            mat4 W = mat4_mul(mat4_rot_z(yaw), mat4_rot_x(-pitch));
            mat4 Rac = mat4_identity();
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) Rac.m[j * 4 + i] = c->R_ac[i * 3 + j];
            mat4 Rac_t = mat4_identity();
            for (int i = 0; i < 3; i++)
                for (int j = 0; j < 3; j++) Rac_t.m[j * 4 + i] = c->R_ac[j * 3 + i];
            mat4 Wc = mat4_mul(Rac, mat4_mul(W, Rac_t));
            mat4 Rr = fb->rest, Rri = fb->rest_inv;
            Rr.m[12] = Rr.m[13] = Rr.m[14] = 0.0f, Rri.m[12] = Rri.m[13] = Rri.m[14] = 0.0f;
            float rv[3];
            mat_rv(mat4_mul(Rri, mat4_mul(Wc, Rr)), rv);
            for (int k = 0; k < 3; k++) P->base.rot[b][k] = fmaxf(fb->lo[3 + k], fminf(fb->hi[3 + k], fb->free[3 + k] ? rv[k] : 0.0f));
        }
    // the parameters
    float x[MF_MAX_KEYS + MF_MAX_BONES * 6 + MF_MAX_CTRL];
    float unit = 1000.0f * c->face_size; // a key at 1 or a rotation of 1 rad weighs like a move of the face's size
    if (controls) {
        for (int i = 0; i < c->ctrl_count; i++) {
            MfcParam* p = &P->par[P->np];
            p->kind = 2, p->index = i, p->lo = c->ctrl[i].lo, p->hi = c->ctrl[i].hi, p->scale = 0.15f * unit;
            x[P->np] = fmaxf(p->lo, fminf(p->hi, pose->ctrl[i]));
            P->prev[P->np] = x[P->np];
            P->np++;
        }
    } else {
        for (int k = 0; k < c->key_count; k++) {
            MfcParam* p = &P->par[P->np];
            p->kind = 0, p->index = k, p->lo = c->key[k].lo, p->hi = c->key[k].hi, p->scale = 0.15f * unit;
            x[P->np] = fmaxf(p->lo, fminf(p->hi, pose->key[k]));
            P->prev[P->np] = x[P->np];
            if (c->key[k].arkit >= 0) P->prior[k] = f->arkit[c->key[k].arkit], P->has_prior = o->w_prior > 0.0f;
            P->np++;
        }
        for (int b = 0; b < c->bone_count; b++) {
            const MfBone* fb = &c->bone[b];
            if (gaze_eyes && fb->eye >= 0) continue;
            for (int ch = 0; ch < 6; ch++) {
                if (!fb->free[ch]) continue;
                MfcParam* p = &P->par[P->np];
                p->kind = 1, p->index = b, p->ch = ch, p->lo = fb->lo[ch], p->hi = fb->hi[ch];
                p->scale = ch < 3 ? 1000.0f * 0.5f : 0.15f * unit; // 1 mm of location weighs 0.5 mm
                float v = ch < 3 ? pose->loc[b][ch] : pose->rot[b][ch - 3];
                x[P->np] = fmaxf(p->lo, fminf(p->hi, v));
                P->prev[P->np] = x[P->np];
                P->np++;
            }
        }
    }
    int used = 0;
    if (P->np > 0) mfc_lm(P, x, o->iterations, &used);
    MfPose out;
    mfc_unpack(P, x, &out);
    if (controls) {
        mfc_ctrl_eval(c, out.ctrl, out.key, out.loc, out.rot);
    }
    // the fit (mm on the character)
    float* r = malloc((size_t)(P->na > 0 ? P->na : 1) * 3 * sizeof(float));
    double e = 0.0;
    if (r) {
        float wy = P->wy;
        P->wy = 1.0f;
        mfc_point_res(P, &out, r);
        P->wy = wy;
        for (int i = 0; i < P->na * 3; i++) e += (double)r[i] * r[i];
        free(r);
    }
    out.rms_mm = P->na > 0 ? (float)sqrt(e / P->na) : 0.0f;
    out.iterations = used;
    mat4 G = mfc_head_world(c, f, cam_to_world);
    mat4 Hw = mat4_mul(G, c->head_rest); // the head bone's world pose (armature space at rest -> world)
    memcpy(out.head, Hw.m, sizeof out.head);
    *pose = out;
    free(P);
    return true;
}

int mf_char_bone_records(const MfChar* c, const MfPose* pose, float* out) {
    mat4 Hw;
    memcpy(Hw.m, pose->head, sizeof Hw.m);
    mat4 hri;
    if (!mat4_inverse(c->head_rest, &hri)) hri = mat4_identity();
    mat4 G = mat4_mul(Hw, hri); // world <- armature space (the head's motion)
    mat4 D[MF_MAX_BONES];
    mfc_bone_mats(c, (const float (*)[3])pose->loc, (const float (*)[3])pose->rot, D);
    for (int b = -1; b < c->bone_count; b++) {
        mat4 P = b < 0 ? Hw : mat4_mul(G, mat4_mul(D[b], c->bone[b].rest));
        float* o = &out[(b + 1) * MB_FBONE_FLOATS];
        o[0] = P.m[12], o[1] = P.m[13], o[2] = P.m[14];
        P.m[12] = P.m[13] = P.m[14] = 0.0f;
        quat_from_mat4(P, &o[3]);
        quat_normalize(&o[3]);
    }
    return c->bone_count + 1;
}

void mf_char_apply(Scene* s, MfChar* c, const MfPose* pose) {
    for (int k = 0; k < c->key_count; k++) {
        const MfKey* kk = &c->key[k];
        for (int q = 0; q < kk->n; q++) shapekey_set_value(&s->meshes[c->mesh[kk->mesh[q]].mesh], kk->key[q], pose->key[k]);
    }
    Armature* a = c->arm_obj >= 0 ? object_armature(s, &s->objects[c->arm_obj]) : NULL;
    if (a) {
        mat4 Hw;
        memcpy(Hw.m, pose->head, sizeof Hw.m);
        armature_set_pose_matrix(a, c->head, mat4_mul(c->arm_inv, Hw));
        for (int b = 0; b < c->bone_count; b++) {
            Bone* bn = &a->bones[c->bone[b].arm_bone];
            bn->loc = v3(pose->loc[b][0], pose->loc[b][1], pose->loc[b][2]);
            quat_from_mat4(rv_mat(pose->rot[b]), bn->quat);
            quat_normalize(bn->quat);
        }
    }
    if (a && c->ctrl_count > 0) {
        float key[MF_MAX_KEYS], loc[MF_MAX_BONES][3], rot[MF_MAX_BONES][3];
        memset(c->ctrl_valid, 0, sizeof c->ctrl_valid);
        mfc_ctrl_eval(c, pose->ctrl, key, loc, rot);
    }
    scene_update_world(s);
}

void mf_char_scene_points(const MfChar* c, vec3* out) {
    for (int i = 0; i < MF_LM; i++) out[i] = v3(0, 0, 0);
    for (int mi = 0; mi < c->mesh_count; mi++) {
        const Object* o = &c->s->objects[c->mesh[mi].obj];
        uint32_t count = 0;
        uint64_t key = 0;
        const vec3* p = pick_deformed_positions(c->s, o, &count, &key);
        if (!p) continue;
        mat4 W = object_matrix(o);
        for (int i = 0; i < MF_LM; i++) {
            const MfProbe* pr = &c->probe[i];
            if (!pr->bound || pr->mesh != mi) continue;
            vec3 q = v3(0, 0, 0);
            for (int t = 0; t < 3; t++)
                if (pr->v[t] < count) q = v3_add(q, v3_scale(p[pr->v[t]], pr->bary[t]));
            out[i] = mat4_mul_point(W, q);
        }
    }
}

void mf_char_pose_from_scene(const MfChar* c, MfPose* p) {
    mf_pose_rest(c, p);
    for (int k = 0; k < c->key_count; k++) {
        const MfKey* kk = &c->key[k];
        const Mesh* m = &c->s->meshes[c->mesh[kk->mesh[0]].mesh];
        p->key[k] = m->sk ? m->sk->keys[kk->key[0]].value : 0.0f;
    }
    Armature* a = c->arm_obj >= 0 ? object_armature(c->s, &c->s->objects[c->arm_obj]) : NULL;
    if (!a) return;
    for (int b = 0; b < c->bone_count; b++) {
        mat4 L = armature_pose_to_local(a, c->bone[b].arm_bone, a->bones[c->bone[b].arm_bone].pose);
        p->loc[b][0] = L.m[12], p->loc[b][1] = L.m[13], p->loc[b][2] = L.m[14];
        mat_rv(L, p->rot[b]);
    }
    mat4 Hw = mat4_mul(c->arm_world, a->bones[c->head].pose);
    memcpy(p->head, Hw.m, sizeof p->head);
}

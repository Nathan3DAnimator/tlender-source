#include "armature.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "charmap.h"
#include "i18n.h"
#include "picker.h"
#include "rig_euler.h"
#include "platform.h"
#include "scene.h"

// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

void armature_init(Armature* a) {
    memset(a, 0, sizeof *a);
    a->used = true;
    a->active = -1;
    a->display = ARM_OCTAHEDRAL;
    a->show_shapes = true; // Blender's Shapes overlay starts on
    arm_dynamics_defaults(&a->dyn);
}

void armature_free(Armature* a) {
    armature_rig_free(a);
    picker_free(a);
    charmap_free(a->charmap);
    free(a->bones);
    free(a->bbone_mats);
    memset(a, 0, sizeof *a);
}

bool armature_copy(Armature* dst, const Armature* src) {
    *dst = *src;
    dst->rig = NULL;
    dst->bones = NULL;
    dst->bone_count = dst->bone_cap = 0;
    dst->bbone_mats = NULL; // runtime: armature_update rebuilds it
    dst->bbone_mat_count = dst->bbone_mat_cap = 0;
    dst->charmap = NULL;
    if (!picker_copy(dst, src)) {
        armature_init(dst);
        return false;
    }
    if (src->bone_count) {
        dst->bones = malloc(sizeof *dst->bones * (size_t)src->bone_count);
        if (!dst->bones) {
            picker_free(dst);
            armature_init(dst);
            return false;
        }
        memcpy(dst->bones, src->bones, sizeof *dst->bones * (size_t)src->bone_count);
        for (int b = 0; b < src->bone_count; b++) dst->bones[b].bbone_rest_key = 0;
        dst->bone_count = dst->bone_cap = src->bone_count;
    }
    dst->charmap = charmap_copy(src->charmap); // NULL for most armatures (a map lost without memory is made again)
    return true;
}

static uint32_t bone_name_hash(const char* s) {
    uint32_t h = 2166136261u;
    for (; *s; s++) h = (h ^ (uint8_t)*s) * 16777619u;
    return h;
}

#define NAME_PROBES 32
#define NAME_INDEX_MAX_BONES 1400

// The name index again from the bones (a lookup missed it: new, renamed or removed bones, a copied armature).
static void name_index_build(Armature* a) {
    memset(a->name_slot, 0, sizeof a->name_slot);
    for (int b = 0; b < a->bone_count; b++) {
        uint32_t h = bone_name_hash(a->bones[b].name);
        for (int p = 0; p < NAME_PROBES; p++) {
            uint16_t* slot = &a->name_slot[(h + (uint32_t)p) & (ARMATURE_NAME_SLOTS - 1)];
            if (!*slot) {
                *slot = (uint16_t)(b + 1);
                break;
            }
        }
    }
}

int armature_find_bone(const Armature* a, const char* name) {
    if (!name || !name[0]) return -1;
    bool indexed = a->bone_count <= NAME_INDEX_MAX_BONES;
    if (indexed) {
        uint32_t h = bone_name_hash(name);
        for (int p = 0; p < NAME_PROBES; p++) {
            int v = a->name_slot[(h + (uint32_t)p) & (ARMATURE_NAME_SLOTS - 1)];
            if (!v) break;
            if (v - 1 < a->bone_count && strcmp(a->bones[v - 1].name, name) == 0) return v - 1;
        }
    }
    for (int b = 0; b < a->bone_count; b++)
        if (strcmp(a->bones[b].name, name) == 0) {
            if (indexed) name_index_build((Armature*)a); // the index was stale: it finds this name from now on
            return b;
        }
    return -1;
}

// Unique bone name: the stem if free, else stem.NNN with the lowest free number (a copy of "Bone.001" is
// "Bone.002"), like Blender.
static void unique_bone_name(const Armature* a, int except, const char* base, char* out) {
    char stem[TL_BONE_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base && base[0] ? base : "Bone");
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    snprintf(out, TL_BONE_NAME_LEN, "%s", stem);
    for (int n = 1; n <= a->bone_count + 1; n++) {
        bool taken = false;
        for (int b = 0; b < a->bone_count && !taken; b++) taken = b != except && strcmp(a->bones[b].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_BONE_NAME_LEN, "%s.%03d", stem, n);
    }
}

int armature_add_bone(Armature* a, const char* name, vec3 head, vec3 tail) {
    if (a->bone_count + 1 > a->bone_cap) {
        int cap = a->bone_cap ? a->bone_cap * 2 : 8;
        Bone* b = realloc(a->bones, sizeof *b * (size_t)cap);
        if (!b) return -1;
        a->bones = b;
        a->bone_cap = cap;
    }
    Bone* b = &a->bones[a->bone_count];
    memset(b, 0, sizeof *b);
    unique_bone_name(a, -1, name, b->name);
    b->parent = -1;
    b->head = head;
    b->tail = tail;
    b->deform = true;
    // Blender's defaults for a new bone (ED_armature_ebone_add)
    b->rad_head = 0.10f;
    b->rad_tail = 0.05f;
    b->env_dist = 0.25f;
    b->env_weight = 1.0f;
    quat_identity(b->quat);
    b->scale = v3(1, 1, 1);
    b->shape_scale = 1.0f;
    for (int k = 0; k < 3; k++) {
        b->ik_min[k] = -TL_PI;
        b->ik_max[k] = TL_PI;
    }
    bone_shape_defaults(b);
    bone_bbone_defaults(b);
    bone_dynamics_defaults(&b->dyn);
    bone_tissue_defaults(&b->tissue);
    b->rig_module = -1; // not in a generated rig's module
    b->rest = b->pose = mat4_identity();
    a->revision++;
    return a->bone_count++;
}

void armature_rename_bone(Armature* a, int bone, const char* name) {
    if (bone < 0 || bone >= a->bone_count) return;
    char out[TL_BONE_NAME_LEN];
    unique_bone_name(a, bone, name, out);
    // Constraints of the armature that point at the old name follow it.
    char old[TL_BONE_NAME_LEN];
    memcpy(old, a->bones[bone].name, sizeof old);
    memcpy(a->bones[bone].name, out, sizeof out);
    if (a->charmap) charmap_bone_renamed(a->charmap, old, out);
    for (int b = 0; b < a->bone_count; b++)
        for (int c = 0; c < a->bones[b].con_count; c++) {
            BoneConstraint* con = &a->bones[b].cons[c];
            if (con->target_obj[0]) continue; // a bone of another armature
            if (old[0] && strcmp(con->target, old) == 0) memcpy(con->target, out, sizeof out);
            if (old[0] && strcmp(con->pole, old) == 0) memcpy(con->pole, out, sizeof out);
            if (old[0] && constraint_uses_list(con->type)) con_list_rename(con, old, out);
        }
    for (int b = 0; b < a->bone_count; b++) // and so do the mesh picking controls
        if (old[0] && strcmp(a->bones[b].pick_bone, old) == 0) memcpy(a->bones[b].pick_bone, out, sizeof out);
    for (int b = 0; b < a->bone_count; b++) // and the custom shapes drawn at another bone
        if (old[0] && strcmp(a->bones[b].shape_xform, old) == 0) memcpy(a->bones[b].shape_xform, out, sizeof out);
    picker_bone_renamed(a, old, out); // and the picker's buttons
    a->revision++;
}

bool armature_bone_is_ancestor(const Armature* a, int ancestor, int bone) {
    if (bone < 0 || bone >= a->bone_count) return false;
    int j = a->bones[bone].parent;
    for (int guard = 0; j >= 0 && j < a->bone_count && guard <= a->bone_count; guard++) {
        if (j == ancestor) return true;
        j = a->bones[j].parent;
    }
    return false;
}

bool armature_set_bone_parent(Armature* a, int bone, int parent, bool connected) {
    if (bone < 0 || bone >= a->bone_count || parent >= a->bone_count || bone == parent) return false;
    if (parent >= 0 && armature_bone_is_ancestor(a, bone, parent)) return false;
    Bone* b = &a->bones[bone];
    b->parent = parent;
    b->connected = parent >= 0 && connected;
    if (b->connected) b->head = a->bones[parent].tail; // Blender moves the child's head onto the parent's tail
    a->revision++;
    return true;
}

int armature_delete_selected(Armature* a) {
    int n = a->bone_count, removed = 0;
    int* remap = malloc(sizeof *remap * (size_t)(n ? n : 1));
    if (!remap) return 0;
    // Children of a removed bone go to its parent (the first one kept up the chain), unconnected.
    for (int b = 0; b < n; b++) {
        Bone* bone = &a->bones[b];
        int p = bone->parent, guard = 0;
        while (p >= 0 && p < n && a->bones[p].select && guard++ <= n) p = a->bones[p].parent;
        if (p != bone->parent) {
            bone->parent = p;
            bone->connected = false;
        }
    }
    int w = 0;
    for (int b = 0; b < n; b++) {
        if (a->bones[b].select) {
            remap[b] = -1;
            removed++;
            continue;
        }
        remap[b] = w;
        if (w != b) a->bones[w] = a->bones[b];
        w++;
    }
    for (int b = 0; b < w; b++)
        if (a->bones[b].parent >= 0) a->bones[b].parent = remap[a->bones[b].parent];
    a->active = a->active >= 0 && a->active < n ? remap[a->active] : -1;
    a->bone_count = w;
    free(remap);
    if (removed) a->revision++;
    return removed;
}

int armature_extrude(Armature* a) {
    int n = a->bone_count, added = 0;
    for (int b = 0; b < n; b++) {
        if (!a->bones[b].select_tail) continue;
        Bone src = a->bones[b]; // the array may move
        int nb = armature_add_bone(a, src.name, src.tail, src.tail); // starts at zero length: the grab gives it one
        if (nb < 0) break;
        a->bones[nb].parent = b;
        a->bones[nb].connected = true;
        a->bones[nb].roll = src.roll;
        a->bones[nb].deform = src.deform;
        added++;
    }
    if (!added) return 0;
    // The new tails become the selection (the grab that follows moves them).
    for (int b = 0; b < a->bone_count; b++) {
        bool is_new = b >= n;
        a->bones[b].select = false;
        a->bones[b].select_head = false;
        a->bones[b].select_tail = is_new;
    }
    a->active = a->bone_count - 1;
    return added;
}

void armature_select_all(Armature* a, int action, bool edit) {
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        if (bone->hide || (bone->hide_select && action != 1)) continue; // an unselectable bone is still deselected
        bool v = action == 0 ? true : (action == 1 ? false : !(bone->select || (edit && (bone->select_head || bone->select_tail))));
        bone->select = v;
        if (edit) bone->select_head = bone->select_tail = v;
    }
}

int armature_selected_count(const Armature* a) {
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) n += a->bones[b].select ? 1 : 0;
    return n;
}

// ---------------------------------------------------------------------------
// Matrices
// ---------------------------------------------------------------------------

mat4 bone_rest_matrix(vec3 head, vec3 tail, float roll) {
    // Blender's vec_roll_to_mat3_normalized: the rotation taking +Y to the bone direction with the least twist,
    // then the roll about it.
    vec3 nor = v3_sub(tail, head);
    float len = v3_len(nor);
    nor = len > 1e-9f ? v3_scale(nor, 1.0f / len) : v3(0, 1, 0);
    const float SAFE = 6.1e-3f, CRITICAL = 2.5e-4f;
    float x = nor.x, y = nor.y, z = nor.z;
    float theta = 1.0f + y, theta_alt = x * x + z * z;
    float bm[3][3]; // [column][row]
    if (theta > SAFE || theta_alt > CRITICAL * CRITICAL) {
        bm[0][1] = -x;
        bm[1][0] = x;
        bm[1][1] = y;
        bm[1][2] = z;
        bm[2][1] = -z;
        if (theta <= SAFE) theta = theta_alt * 0.5f + theta_alt * theta_alt * 0.125f;
        bm[0][0] = 1 - x * x / theta;
        bm[2][2] = 1 - z * z / theta;
        bm[2][0] = bm[0][2] = -x * z / theta;
    } else { // pointing down -Y: symmetry about Z
        memset(bm, 0, sizeof bm);
        bm[0][0] = -1.0f;
        bm[1][1] = -1.0f;
        bm[2][2] = 1.0f;
    }
    mat4 b = mat4_identity();
    for (int c = 0; c < 3; c++)
        for (int r = 0; r < 3; r++) b.m[c * 4 + r] = bm[c][r];
    mat4 m = mat4_mul(mat4_rot_axis(nor, roll), b);
    m.m[12] = head.x;
    m.m[13] = head.y;
    m.m[14] = head.z;
    return m;
}

float bone_roll_from_z(vec3 head, vec3 tail, vec3 z) {
    vec3 nor = v3_norm(v3_sub(tail, head));
    mat4 m = bone_rest_matrix(head, tail, 0.0f);
    vec3 z0 = v3(m.m[8], m.m[9], m.m[10]);
    vec3 proj = v3_sub(z, v3_scale(nor, v3_dot(z, nor)));
    if (v3_len(proj) < 1e-8f) return 0.0f;
    proj = v3_norm(proj);
    return atan2f(v3_dot(v3_cross(z0, proj), nor), v3_dot(z0, proj));
}

// The channels as a matrix (Blender's BKE_pchan_to_mat4: a connected bone's location is ignored).
static mat4 chan_matrix(const Bone* b) {
    float q[4];
    memcpy(q, b->quat, sizeof q);
    quat_normalize(q);
    vec3 loc = b->connected && b->parent >= 0 ? v3(0, 0, 0) : b->loc;
    return mat4_mul(mat4_translate(loc), mat4_mul(mat4_from_quat(q), mat4_scale(b->scale)));
}

static mat4 rigid_inverse(mat4 m) {
    mat4 inv;
    return mat4_inverse(m, &inv) ? inv : mat4_identity();
}

static vec3 xf_col(mat4 m, int c) { return v3(m.m[c * 4], m.m[c * 4 + 1], m.m[c * 4 + 2]); }
static void xf_set_col(mat4* m, int c, vec3 v) {
    m->m[c * 4] = v.x;
    m->m[c * 4 + 1] = v.y;
    m->m[c * 4 + 2] = v.z;
}
static vec3 xf_size(mat4 m) { return v3(v3_len(xf_col(m, 0)), v3_len(xf_col(m, 1)), v3_len(xf_col(m, 2))); }
static void xf_rescale(mat4* m, vec3 s) {
    for (int c = 0; c < 3; c++) xf_set_col(m, c, v3_scale(xf_col(*m, c), v3_get(s, c)));
}
// Blender's mat4_to_size_fix_shear: the axis lengths scaled so their product is the matrix's volume.
static vec3 xf_size_fix_shear(mat4 m) {
    vec3 s = xf_size(m);
    float vol = s.x * s.y * s.z;
    if (vol != 0.0f) s = v3_scale(s, cbrtf(fabsf(mat4_det3(m) / vol)));
    return s;
}

// Blender's BKE_bone_parent_transform_calc_from_matrices.
void bone_parent_xf(const Bone* b, const Bone* p, mat4 ppose, BoneParentXf* x) {
    x->post_scale = v3(1, 1, 1);
    if (!p) {
        x->rotscale = b->rest;
        x->loc = b->no_local_location ? mat4_translate(xf_col(b->rest, 3)) : b->rest;
        return;
    }
    mat4 offs = mat4_mul(rigid_inverse(p->rest), b->rest);
    int mode = b->inherit_scale < BONE_INHERIT_SCALE_COUNT ? b->inherit_scale : BONE_INHERIT_SCALE_FULL;
    bool full = !b->hinge && mode == BONE_INHERIT_SCALE_FULL;
    if (full) {
        x->rotscale = mat4_mul(ppose, offs);
    } else {
        mat4 t;
        if (!b->hinge) {
            t = ppose;
            switch (mode) {
            case BONE_INHERIT_SCALE_NONE:
            case BONE_INHERIT_SCALE_AVERAGE: mat4_ortho_stable(&t, 1, true); break;
            case BONE_INHERIT_SCALE_ALIGNED:
                mat4_ortho_stable(&t, 1, false);
                x->post_scale = xf_size(t);
                xf_rescale(&t, v3(1.0f / fmaxf(x->post_scale.x, 1e-30f), 1.0f / fmaxf(x->post_scale.y, 1e-30f),
                                  1.0f / fmaxf(x->post_scale.z, 1e-30f)));
                break;
            case BONE_INHERIT_SCALE_NONE_LEGACY: {
                vec3 s = xf_size(t);
                xf_rescale(&t, v3(s.x > 0 ? 1.0f / s.x : 0, s.y > 0 ? 1.0f / s.y : 0, s.z > 0 ? 1.0f / s.z : 0));
                break;
            }
            default: break; // Full, Fix Shear: the scale and the shear stay
            }
        } else {
            t = p->rest;
            switch (mode) {
            case BONE_INHERIT_SCALE_FULL: xf_rescale(&t, xf_size(ppose)); break;
            case BONE_INHERIT_SCALE_FIX_SHEAR: xf_rescale(&t, xf_size_fix_shear(ppose)); break;
            case BONE_INHERIT_SCALE_ALIGNED: x->post_scale = xf_size_fix_shear(ppose); break;
            default: break;
            }
        }
        if (mode == BONE_INHERIT_SCALE_AVERAGE) {
            float f = cbrtf(fabsf(mat4_det3(ppose)));
            for (int c = 0; c < 3; c++) xf_set_col(&t, c, v3_scale(xf_col(t, c), f));
        }
        x->rotscale = mat4_mul(t, offs);
        if (mode == BONE_INHERIT_SCALE_FIX_SHEAR) mat4_ortho_stable(&x->rotscale, 1, false);
    }
    if (b->no_local_location) { // the parent's axes (with its scale) at the bone's head
        mat4 r = ppose;
        r.m[12] = r.m[13] = r.m[14] = 0.0f;
        x->loc = mat4_mul(mat4_translate(mat4_mul_point(ppose, xf_col(offs, 3))), r);
    } else {
        x->loc = full ? x->rotscale : mat4_mul(ppose, offs);
    }
}

mat4 bone_parent_xf_apply(const BoneParentXf* x, mat4 chan) {
    mat4 r = mat4_mul(x->rotscale, chan);
    xf_set_col(&r, 3, mat4_mul_point(x->loc, xf_col(chan, 3)));
    xf_rescale(&r, x->post_scale);
    return r;
}

mat4 bone_parent_xf_unapply(const BoneParentXf* x, mat4 pose) {
    mat4 r = mat4_mul(rigid_inverse(x->rotscale), pose);
    xf_set_col(&r, 3, mat4_mul_point(rigid_inverse(x->loc), xf_col(pose, 3)));
    vec3 s = x->post_scale;
    xf_rescale(&r, v3(s.x != 0 ? 1.0f / s.x : 0, s.y != 0 ? 1.0f / s.y : 0, s.z != 0 ? 1.0f / s.z : 0));
    return r;
}

static const Bone* bone_parent_of(const Armature* a, int bone) {
    int p = a->bones[bone].parent;
    return p >= 0 && p < a->bone_count && p != bone ? &a->bones[p] : NULL;
}

mat4 armature_pose_to_local(const Armature* a, int bone, mat4 pose) {
    const Bone* p = bone_parent_of(a, bone);
    BoneParentXf x;
    bone_parent_xf(&a->bones[bone], p, p ? p->pose : mat4_identity(), &x);
    return bone_parent_xf_unapply(&x, pose);
}

mat4 armature_local_to_pose(const Armature* a, int bone, mat4 local) {
    const Bone* p = bone_parent_of(a, bone);
    BoneParentXf x;
    bone_parent_xf(&a->bones[bone], p, p ? p->pose : mat4_identity(), &x);
    return bone_parent_xf_apply(&x, local);
}

mat4 bone_deform_matrix(const Bone* b) { return mat4_mul(b->pose, rigid_inverse(b->rest)); }

mat4 armature_bone_base(const Armature* a, int bone) { return armature_local_to_pose(a, bone, mat4_identity()); }

// FK: rest and pose matrices from the channels, parents first (walk up to an evaluated bone, evaluate back down; a
// cycle is cut at its top). Writes into out (b->pose when out is NULL).
static void armature_fk(Armature* a, mat4* out) {
    int n = a->bone_count;
    for (int i = 0; i < n; i++) {
        Bone* b = &a->bones[i];
        if (b->parent >= n || b->parent == i) b->parent = -1;
        b->rest = bone_rest_matrix(b->head, b->tail, b->roll);
        b->length = v3_len(v3_sub(b->tail, b->head));
    }
    enum { STACK = 256 };
    uint8_t mark_buf[STACK];
    int walk_buf[STACK];
    uint8_t* mark = n <= STACK ? mark_buf : calloc((size_t)n, 1);
    int* walk = n <= STACK ? walk_buf : malloc(sizeof *walk * (size_t)n);
    if (!mark || !walk) {
        if (mark != mark_buf) free(mark);
        if (walk != walk_buf) free(walk);
        return;
    }
    memset(mark, 0, (size_t)n);
    for (int i = 0; i < n; i++) {
        if (mark[i] == 2) continue;
        int depth = 0;
        for (int j = i; j >= 0 && mark[j] == 0; j = a->bones[j].parent) {
            mark[j] = 1;
            walk[depth++] = j;
        }
        for (int k = depth - 1; k >= 0; k--) {
            Bone* b = &a->bones[walk[k]];
            bool parented = b->parent >= 0 && mark[b->parent] == 2;
            const Bone* p = parented ? &a->bones[b->parent] : NULL;
            BoneParentXf x;
            bone_parent_xf(b, p, p ? (out ? out[b->parent] : p->pose) : mat4_identity(), &x);
            mat4 pose = bone_parent_xf_apply(&x, a->rest_position ? mat4_identity() : chan_matrix(b));
            if (out) out[walk[k]] = pose;
            else b->pose = pose;
            mark[walk[k]] = 2;
        }
    }
    if (mark != mark_buf) free(mark);
    if (walk != walk_buf) free(walk);
}



void armature_update(Armature* a) {
    if (a->bone_count == 0) return;
    armature_fk(a, NULL);
    if (!a->rest_position) armature_constraints(a);
    armature_bbone_update(a);
}

void armature_update_fk(Armature* a, mat4* out) {
    if (a->bone_count) armature_fk(a, out);
}

void armature_pose_reset(Armature* a, bool selected_only, int channels) {
    for (int i = 0; i < a->bone_count; i++) {
        Bone* b = &a->bones[i];
        if (selected_only && !b->select) continue;
        if (channels & KEY_LOC) b->loc = v3(0, 0, 0);
        if (channels & KEY_ROT) quat_identity(b->quat);
        if (channels & KEY_SCALE) b->scale = v3(1, 1, 1);
    }
    armature_update(a);
}

void armature_set_pose_matrix(Armature* a, int bone, mat4 pose) {
    if (bone < 0 || bone >= a->bone_count) return;
    Bone* b = &a->bones[bone];
    mat4 rot;
    mat4 chan = armature_pose_to_local(a, bone, pose);
    vec3 loc, scale;
    mat4_decompose(chan, &loc, &rot, &scale);
    float q[4];
    quat_from_mat4(rot, q);
    float d = q[0] * b->quat[0] + q[1] * b->quat[1] + q[2] * b->quat[2] + q[3] * b->quat[3];
    if (d < 0.0f) // the same rotation, on the side of the previous quaternion (smooth keys)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    if (!b->connected) b->loc = loc; // a connected bone can't move away from its parent
    memcpy(b->quat, q, sizeof q);
    b->scale = scale;
}

vec3 bone_pose_head(const Bone* b) { return v3(b->pose.m[12], b->pose.m[13], b->pose.m[14]); }
vec3 bone_pose_tail(const Bone* b) { return mat4_mul_point(b->pose, v3(0, b->length, 0)); }

// ---------------------------------------------------------------------------
// Armature modifier
// ---------------------------------------------------------------------------

typedef struct Affine { float m[12]; } Affine; // rows of a 3 x 4 matrix

static Affine affine(mat4 m) {
    Affine a;
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) a.m[r * 4 + c] = m.m[c * 4 + r];
    return a;
}

typedef struct DeformJob {
    const Mesh* m;
    const DeformLayout* l;
    const float (*mats)[12]; // object space: per group its bone's matrix, or a B-Bone's segments + 1 joint matrices
    const vec3* in;          // the vertices before the modifier (Mesh.co, or the shape keys' result)
    vec3* out;
    uint32_t n, chunk;
} DeformJob;

static void deform_chunk(void* arg, int c) {
    const DeformJob* j = arg;
    const Mesh* m = j->m;
    const uint32_t* gbase = j->l->gbase;
    const uint8_t* gon = j->l->gon;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk < j->n ? v0 + j->chunk : j->n;
    for (uint32_t v = v0; v < v1; v++) {
        vec3 p = j->in[v];
        float sx = 0, sy = 0, sz = 0, sum = 0;
        for (uint32_t k = m->infl_start[v]; k < m->infl_start[v + 1]; k++) {
            int g = m->infl_group[k];
            if (!gon[g]) continue;
            float w = m->infl_w[k];
            const float* a = j->mats[gbase[g]];
            if (gon[g] == 2) {
                // B-Bone (Blender's b_bone_deform): the two joints around the vertex, blended by its place on the bone
                a = j->mats[gbase[g] + m->infl_bseg[k]];
                const float* b = a + 12;
                float wb = w * m->infl_bblend[k], wa = w - wb;
                sx += wa * (a[0] * p.x + a[1] * p.y + a[2] * p.z + a[3]) + wb * (b[0] * p.x + b[1] * p.y + b[2] * p.z + b[3]);
                sy += wa * (a[4] * p.x + a[5] * p.y + a[6] * p.z + a[7]) + wb * (b[4] * p.x + b[5] * p.y + b[6] * p.z + b[7]);
                sz += wa * (a[8] * p.x + a[9] * p.y + a[10] * p.z + a[11]) + wb * (b[8] * p.x + b[9] * p.y + b[10] * p.z + b[11]);
                sum += w;
                continue;
            }
            sx += w * (a[0] * p.x + a[1] * p.y + a[2] * p.z + a[3]);
            sy += w * (a[4] * p.x + a[5] * p.y + a[6] * p.z + a[7]);
            sz += w * (a[8] * p.x + a[9] * p.y + a[10] * p.z + a[11]);
            sum += w;
        }
        // Blender: the weighted mean of the bones' results; vertices with (almost) no weight stay.
        j->out[v] = sum > 1e-4f ? v3(sx / sum, sy / sum, sz / sum) : p;
    }
}

typedef struct MapJob {
    const Armature* a;
    const Mesh* m;
    mat4 to_arm;
    const int* gbone;
    const uint8_t* gon;
    const uint32_t *gstart, *vv; // influences sorted by group: their vertices
    uint8_t* s1;
    float* b1;
} MapJob;

static void map_group(void* arg, int g) {
    MapJob* j = arg;
    if (j->gon[g] != 2) return;
    uint32_t s = j->gstart[g];
    armature_bbone_map_vertices(j->a, j->gbone[g], j->to_arm, j->m->co, j->vv + s, j->gstart[g + 1] - s, j->s1 + s, j->b1 + s);
}

// Where each B-Bone influence sits on its bone (segment + blend): computed when the weights, the vertices, the mesh's
// place on the armature or a B-Bone's rest shape change, so a frame only blends. The groups are mapped over the cores.
static bool bbone_mapping_update(const Armature* a, mat4 rel, mat4 rel_inv, Mesh* m, const int* gbone, const uint8_t* gon) {
    int ng = m->vgroup_count;
    uint32_t total = m->infl_start[m->vert_count];
    uint64_t key = 1469598103934665603ull;
#define KEY(x) do { const unsigned char* kp_ = (const unsigned char*)&(x); \
        for (size_t ki_ = 0; ki_ < sizeof(x); ki_++) key = (key ^ kp_[ki_]) * 1099511628211ull; } while (0)
    KEY(m->weight_revision);
    KEY(m->revision);
    KEY(m->vert_count);
    KEY(total);
    for (int k = 0; k < 16; k++) {
        int64_t q = (int64_t)llroundf(rel.m[k] * 1e5f);
        KEY(q);
    }
    for (int g = 0; g < ng; g++) {
        if (gon[g] != 2) continue;
        uint64_t bk = armature_bbone_mapping_key(a, gbone[g]);
        KEY(g);
        KEY(bk);
    }
#undef KEY
    if (key == m->infl_bkey && m->infl_bseg && m->infl_bblend) return true;
    size_t t1 = total ? total : 1;
    uint8_t* seg = realloc(m->infl_bseg, t1);
    if (seg) m->infl_bseg = seg;
    float* blend = realloc(m->infl_bblend, sizeof *blend * t1);
    if (blend) m->infl_bblend = blend;
    uint32_t* gstart = calloc((size_t)ng + 1, sizeof *gstart);
    uint32_t* fill = malloc(sizeof *fill * ((size_t)ng + 1));
    uint32_t* idx = malloc(sizeof *idx * t1);
    uint32_t* vv = malloc(sizeof *vv * t1);
    uint8_t* s1 = malloc(t1);
    float* b1 = malloc(sizeof *b1 * t1);
    bool ok = seg && blend && gstart && fill && idx && vv && s1 && b1;
    if (ok) {
        memset(seg, 0, total);
        memset(blend, 0, sizeof *blend * total);
        // Counting sort of the B-Bone influences by group
        for (uint32_t k = 0; k < total; k++)
            if (gon[m->infl_group[k]] == 2) gstart[m->infl_group[k] + 1]++;
        for (int g = 0; g < ng; g++) gstart[g + 1] += gstart[g];
        memcpy(fill, gstart, sizeof *fill * ((size_t)ng + 1));
        for (uint32_t v = 0; v < m->vert_count; v++)
            for (uint32_t k = m->infl_start[v]; k < m->infl_start[v + 1]; k++) {
                int g = m->infl_group[k];
                if (gon[g] != 2) continue;
                idx[fill[g]] = k;
                vv[fill[g]++] = v;
            }
        MapJob job = { a, m, rel_inv, gbone, gon, gstart, vv, s1, b1 };
        if (gstart[ng] > 20000) tl_parallel_for(ng, map_group, &job);
        else for (int g = 0; g < ng; g++) map_group(&job, g);
        for (uint32_t i = 0; i < gstart[ng]; i++) {
            seg[idx[i]] = s1[i];
            blend[idx[i]] = b1[i];
        }
        m->infl_bkey = key;
    }
    free(gstart);
    free(fill);
    free(idx);
    free(vv);
    free(s1);
    free(b1);
    return ok;
}

void armature_deform_layout_free(DeformLayout* l) {
    if (!l) return;
    free(l->gbone);
    free(l->gbase);
    free(l->gon);
    memset(l, 0, sizeof *l);
}

static uint64_t fnv_bytes(uint64_t h, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ull;
    return h;
}

const DeformLayout* armature_deform_layout(const Armature* a, mat4 rel, Mesh* m) {
    mesh_update_influences(m);
    int ng = m->vgroup_count;
    if (!m->infl_valid || ng == 0) return NULL;
    DeformLayout* l = m->deform_layout;
    if (!l && !(l = m->deform_layout = calloc(1, sizeof *l))) return NULL;
    // The groups' bones by name, found again only when the names, the bones or their deform / segment settings change.
    uint64_t key = fnv_bytes(1469598103934665603ull, &a->revision, sizeof a->revision);
    key = fnv_bytes(key, &a->bone_count, sizeof a->bone_count);
    key = fnv_bytes(key, &a->bones, sizeof a->bones);
    for (int b = 0; b < a->bone_count; b++) {
        // a B-Bone whose matrices are not there yet (armature_update has not run) deforms as a plain bone
        int x = (a->bones[b].deform ? 1 : 0) | a->bones[b].bbone_segments << 1 |
                (armature_bbone_deform_mats(a, b) != NULL) << 8;
        key = fnv_bytes(key, &x, sizeof x);
    }
    for (int g = 0; g < ng; g++) key = fnv_bytes(key, m->vgroups[g].name, strlen(m->vgroups[g].name) + 1);
    if (key != l->names_key || l->group_count != ng) {
        int* gbone = realloc(l->gbone, sizeof *gbone * (size_t)ng);
        if (gbone) l->gbone = gbone;
        uint32_t* gbase = realloc(l->gbase, sizeof *gbase * (size_t)ng);
        if (gbase) l->gbase = gbase;
        uint8_t* gon = realloc(l->gon, (size_t)ng);
        if (gon) l->gon = gon;
        if (!gbone || !gbase || !gon) {
            armature_deform_layout_free(l);
            return NULL;
        }
        uint32_t nmats = 0;
        l->any_bbone = false;
        l->key = 1469598103934665603ull;
        for (int g = 0; g < ng; g++) {
            int b = armature_find_bone(a, m->vgroups[g].name);
            gbone[g] = b;
            gbase[g] = nmats;
            gon[g] = 0;
            if (b >= 0 && a->bones[b].deform) {
                bool bb = armature_bbone_deform_mats(a, b) != NULL;
                gon[g] = bb ? 2 : 1;
                l->any_bbone |= bb;
                nmats += bb ? (uint32_t)a->bones[b].bbone_segments + 1 : 1;
            }
            l->key = fnv_bytes(l->key, &gbase[g], sizeof gbase[g]);
            l->key = fnv_bytes(l->key, &gon[g], 1);
        }
        l->group_count = ng;
        l->mat_count = nmats;
        l->names_key = key;
    }
    mat4 rel_inv;
    if (!mat4_inverse(rel, &rel_inv)) return NULL;
    if (l->any_bbone && !bbone_mapping_update(a, rel, rel_inv, m, l->gbone, l->gon)) return NULL;
    return l;
}

void armature_deform_matrices(const Armature* a, mat4 rel, const DeformLayout* l, float (*out)[12]) {
    mat4 rel_inv;
    if (!mat4_inverse(rel, &rel_inv)) rel_inv = mat4_identity();
    for (int g = 0; g < l->group_count; g++) {
        if (!l->gon[g]) continue;
        const Bone* b = &a->bones[l->gbone[g]];
        if (l->gon[g] == 2) {
            const mat4* def = armature_bbone_deform_mats(a, l->gbone[g]);
            for (int k = 0; k <= b->bbone_segments; k++) {
                Affine x = affine(mat4_mul(rel, mat4_mul(def[k], rel_inv)));
                memcpy(out[l->gbase[g] + k], x.m, sizeof x.m);
            }
            continue;
        }
        mat4 skin = mat4_mul(b->pose, rigid_inverse(b->rest)); // armature space
        Affine x = affine(mat4_mul(rel, mat4_mul(skin, rel_inv)));
        memcpy(out[l->gbase[g]], x.m, sizeof x.m);
    }
}

uint64_t armature_deform_key(const Armature* a, const DeformLayout* l) {
    uint64_t h = l->key;
    for (int g = 0; g < l->group_count; g++) {
        if (!l->gon[g]) continue;
        const Bone* b = &a->bones[l->gbone[g]];
        h = fnv_bytes(h, b->pose.m, sizeof b->pose.m);
        h = fnv_bytes(h, b->rest.m, sizeof b->rest.m);
        if (l->gon[g] == 2)
            h = fnv_bytes(h, armature_bbone_deform_mats(a, l->gbone[g]), sizeof(mat4) * (size_t)(b->bbone_segments + 1));
    }
    return h;
}

// Meshes up to this many vertices deform on the calling thread; larger ones in chunks over the pool.
#define DEFORM_PARALLEL_VERTS 20000
#define DEFORM_CHUNK 4096

// --- Preserve Volume: dual quaternion skinning (Blender's mat4_to_dquat, add_weighted_dq_dq_pivot, mul_v3m3_dq) ---

typedef struct DualQuat {
    float q[4], t[4]; // rotation (w x y z) and the dual part
    float s[12];      // the scale matrix (rows of 3 x 4), armature space
    bool scaled;
} DualQuat;

static bool orthonormal3(mat4 m) {
    for (int i = 0; i < 3; i++) {
        vec3 a = v3(m.m[i * 4], m.m[i * 4 + 1], m.m[i * 4 + 2]);
        if (fabsf(v3_dot(a, a) - 1.0f) > 1e-5f) return false;
        for (int j = 0; j < i; j++)
            if (fabsf(v3_dot(a, v3(m.m[j * 4], m.m[j * 4 + 1], m.m[j * 4 + 2]))) > 1e-5f) return false;
    }
    return true;
}

// Blender's orthogonalize_m4(m, 1): Y normalized, X and Z rebuilt by cross products, the axis lengths kept.
static mat4 ortho_y_cross(mat4 m) {
    vec3 sz = xf_size(m), x = xf_col(m, 0), y = xf_col(m, 1), z = xf_col(m, 2);
    float ly = v3_len(y);
    if (ly > 1e-35f) y = v3_scale(y, 1.0f / ly);
    if (v3_dot(y, x) < 1.0f) {
        z = v3_norm(v3_cross(x, y));
        x = v3_cross(y, z);
    } else if (v3_dot(y, z) < 1.0f) {
        x = v3_norm(v3_cross(y, z));
        z = v3_cross(x, y);
    } else {
        z = v3_norm(v3_cross(v3(y.y, y.z, y.x), y));
        x = v3_cross(y, z);
    }
    xf_set_col(&m, 0, v3_scale(x, sz.x));
    xf_set_col(&m, 1, v3_scale(y, sz.y));
    xf_set_col(&m, 2, v3_scale(z, sz.z));
    return m;
}

static mat4 normalized3_of(mat4 m) {
    vec3 s = xf_size(m);
    for (int c = 0; c < 3; c++)
        if (v3_get(s, c) > 0.0f) xf_set_col(&m, c, v3_scale(xf_col(m, c), 1.0f / v3_get(s, c)));
    return m;
}

// The dual quaternion of a deformation mat (armature space) of a bone at rest basemat.
static void dq_from_mat(DualQuat* dq, mat4 basemat, mat4 mat) {
    mat4 base_rs = mat4_mul(mat, basemat), r;
    vec3 ds = v3_sub(xf_size(base_rs), v3(1, 1, 1));
    if (!orthonormal3(mat) || mat4_det3(mat) < 0.0f || v3_dot(ds, ds) > 1e-8f) {
        float bq[4];
        quat_from_mat4(normalized3_of(ortho_y_cross(base_rs)), bq);
        quat_normalize(bq);
        mat4 base_r = mat4_from_quat(bq);
        xf_set_col(&base_r, 3, xf_col(base_rs, 3));
        mat4 base_inv = rigid_inverse(basemat);
        r = mat4_mul(base_r, base_inv);
        mat4 sm = mat4_mul(basemat, mat4_mul(mat4_mul(rigid_inverse(base_r), base_rs), base_inv));
        for (int i = 0; i < 3; i++)
            for (int c = 0; c < 4; c++) dq->s[i * 4 + c] = sm.m[c * 4 + i];
        dq->scaled = true;
    } else {
        r = mat;
        dq->scaled = false;
    }
    quat_from_mat4(normalized3_of(r), dq->q);
    quat_normalize(dq->q);
    const float* q = dq->q;
    vec3 t = xf_col(r, 3);
    dq->t[0] = -0.5f * (t.x * q[1] + t.y * q[2] + t.z * q[3]);
    dq->t[1] = 0.5f * (t.x * q[0] + t.y * q[3] - t.z * q[2]);
    dq->t[2] = 0.5f * (-t.x * q[3] + t.y * q[0] + t.z * q[1]);
    dq->t[3] = 0.5f * (t.x * q[2] - t.y * q[1] + t.z * q[0]);
}

// One influence into the sum: its scale taken at the vertex p (the pivot) into the translation, so the blend of
// rotations and translations gives each bone's exact result at p (Blender's fix for scaled bones).
static void dq_add_pivot(DualQuat* sum, const DualQuat* dq, vec3 p, float w) {
    float t[4] = { dq->t[0], dq->t[1], dq->t[2], dq->t[3] };
    if (dq->scaled) {
        const float* s = dq->s;
        vec3 d = v3(s[0] * p.x + s[1] * p.y + s[2] * p.z + s[3] - p.x, s[4] * p.x + s[5] * p.y + s[6] * p.z + s[7] - p.y,
                    s[8] * p.x + s[9] * p.y + s[10] * p.z + s[11] - p.z);
        const float* q = dq->q;
        t[0] -= 0.5f * (q[1] * d.x + q[2] * d.y + q[3] * d.z);
        t[1] += 0.5f * (q[0] * d.x + q[2] * d.z - q[3] * d.y);
        t[2] += 0.5f * (q[0] * d.y + q[3] * d.x - q[1] * d.z);
        t[3] += 0.5f * (q[0] * d.z + q[1] * d.y - q[2] * d.x);
    }
    if (dq->q[0] * sum->q[0] + dq->q[1] * sum->q[1] + dq->q[2] * sum->q[2] + dq->q[3] * sum->q[3] < 0.0f) w = -w;
    for (int k = 0; k < 4; k++) {
        sum->q[k] += w * dq->q[k];
        sum->t[k] += w * t[k];
    }
}

static vec3 dq_apply(const DualQuat* dq, vec3 r) {
    float w = dq->q[0], x = dq->q[1], y = dq->q[2], z = dq->q[3];
    float t0 = dq->t[0], t1 = dq->t[1], t2 = dq->t[2], t3 = dq->t[3];
    float len2 = w * w + x * x + y * y + z * z;
    len2 = len2 > 0.0f ? 1.0f / len2 : 0.0f;
    vec3 t = v3(2 * (-t0 * x + w * t1 - t2 * z + y * t3), 2 * (-t0 * y + t1 * z - x * t3 + w * t2), 2 * (-t0 * z + x * t2 + w * t3 - t1 * y));
    vec3 o = v3((w * w + x * x - y * y - z * z) * r.x + 2 * (x * y - w * z) * r.y + 2 * (x * z + w * y) * r.z,
                2 * (x * y + w * z) * r.x + (w * w + y * y - x * x - z * z) * r.y + 2 * (y * z - w * x) * r.z,
                2 * (x * z - w * y) * r.x + 2 * (y * z + w * x) * r.y + (w * w + z * z - x * x - y * y) * r.z);
    return v3_scale(v3_add(o, t), len2);
}

typedef struct DqJob {
    const Mesh* m;
    const DeformLayout* l;
    const DualQuat* dqs; // armature space, as the matrices of armature_deform_matrices
    mat4 to_arm, to_obj; // mesh object space <-> armature space
    const vec3* in;
    vec3* out;
    uint32_t n, chunk;
    // the mix with the plain matrices (armature_deform_from_dq): the matrices in armature space, the weight per vertex
    const mat4* lin;
    const float* blend;
} DqJob;

static void deform_dq_chunk(void* arg, int c) {
    const DqJob* j = arg;
    const Mesh* m = j->m;
    const uint32_t* gbase = j->l->gbase;
    const uint8_t* gon = j->l->gon;
    uint32_t v0 = (uint32_t)c * j->chunk, v1 = v0 + j->chunk < j->n ? v0 + j->chunk : j->n;
    for (uint32_t v = v0; v < v1; v++) {
        vec3 p = mat4_mul_point(j->to_arm, j->in[v]);
        DualQuat sum;
        memset(&sum, 0, sizeof sum);
        float contrib = 0.0f;
        float mixw = j->blend ? j->blend[v] : 1.0f; // how much of the dual quaternion result
        bool mix = j->lin && mixw < 1.0f;
        vec3 lsum = v3(0, 0, 0); // the plain matrices' result, weighted
        for (uint32_t k = m->infl_start[v]; k < m->infl_start[v + 1]; k++) {
            int g = m->infl_group[k];
            if (!gon[g]) continue;
            float w = m->infl_w[k];
            if (w == 0.0f) continue;
            if (gon[g] == 2) { // B-Bone: the two segment joints around the vertex
                const DualQuat* a = &j->dqs[gbase[g] + m->infl_bseg[k]];
                float wb = w * m->infl_bblend[k];
                if (w - wb != 0.0f) dq_add_pivot(&sum, a, p, w - wb);
                if (wb != 0.0f) dq_add_pivot(&sum, a + 1, p, wb);
                if (mix) {
                    const mat4* lm = &j->lin[gbase[g] + m->infl_bseg[k]];
                    lsum = v3_add(lsum, v3_add(v3_scale(mat4_mul_point(lm[0], p), w - wb), v3_scale(mat4_mul_point(lm[1], p), wb)));
                }
            } else {
                dq_add_pivot(&sum, &j->dqs[gbase[g]], p, w);
                if (mix) lsum = v3_add(lsum, v3_scale(mat4_mul_point(j->lin[gbase[g]], p), w));
            }
            contrib += w;
        }
        if (contrib > 1e-4f) {
            for (int k = 0; k < 4; k++) {
                sum.q[k] /= contrib;
                sum.t[k] /= contrib;
            }
            vec3 r = dq_apply(&sum, p);
            if (mix) {
                vec3 lr = v3_scale(lsum, 1.0f / contrib);
                r = v3_add(lr, v3_scale(v3_sub(r, lr), mixw > 0.0f ? mixw : 0.0f));
            }
            j->out[v] = mat4_mul_point(j->to_obj, r);
        } else {
            j->out[v] = j->in[v];
        }
    }
}

static void put_rows(float* o, mat4 m) {
    for (int r = 0; r < 3; r++)
        for (int c = 0; c < 4; c++) o[r * 4 + c] = m.m[c * 4 + r];
}

uint32_t armature_deform_dq_table(const Armature* a, mat4 rel, const DeformLayout* l, float (*out)[12]) {
    mat4 to_arm;
    if (!mat4_inverse(rel, &to_arm)) to_arm = mat4_identity();
    for (int g = 0; g < l->group_count; g++) {
        if (!l->gon[g]) continue;
        const Bone* b = &a->bones[l->gbone[g]];
        int n = l->gon[g] == 2 ? b->bbone_segments + 1 : 1;
        const mat4* def = l->gon[g] == 2 ? armature_bbone_deform_mats(a, l->gbone[g]) : NULL;
        for (int k = 0; k < n; k++) {
            DualQuat dq;
            dq_from_mat(&dq, b->rest, def ? def[k] : bone_deform_matrix(b));
            float* o = out[2 * (l->gbase[g] + (uint32_t)k)];
            memcpy(o, dq.q, sizeof dq.q);
            memcpy(o + 4, dq.t, sizeof dq.t);
            if (dq.scaled) memcpy(o + 8, dq.s, sizeof dq.s);
            else memset(o + 8, 0, sizeof dq.s);
            o[20] = dq.scaled ? 1.0f : 0.0f;
            o[21] = o[22] = o[23] = 0.0f;
        }
    }
    put_rows(out[2 * l->mat_count], to_arm);
    put_rows(out[2 * l->mat_count + 1], rel);
    return 2 * l->mat_count + 2;
}

uint32_t armature_deform_dq_table_blend(const Armature* a, mat4 rel, const DeformLayout* l, float (*out)[12]) {
    uint32_t base = armature_deform_dq_table(a, rel, l, out);
    for (int g = 0; g < l->group_count; g++) {
        if (!l->gon[g]) continue;
        const Bone* b = &a->bones[l->gbone[g]];
        int n = l->gon[g] == 2 ? b->bbone_segments + 1 : 1;
        const mat4* def = l->gon[g] == 2 ? armature_bbone_deform_mats(a, l->gbone[g]) : NULL;
        for (int k = 0; k < n; k++) put_rows(out[base + l->gbase[g] + (uint32_t)k], def ? def[k] : bone_deform_matrix(b));
    }
    return base + l->mat_count;
}

void armature_deform(const Armature* a, mat4 rel, Mesh* m, vec3* out) { armature_deform_from(a, rel, m, m->co, out); }

static void deform_from(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out, bool preserve_volume, const float* blend) {
    const DeformLayout* l = armature_deform_layout(a, rel, m);
    mat4 to_arm;
    if (preserve_volume && l && mat4_inverse(rel, &to_arm)) {
        DualQuat* dqs = malloc(sizeof *dqs * (l->mat_count ? l->mat_count : 1));
        mat4* lin = blend ? malloc(sizeof *lin * (l->mat_count ? l->mat_count : 1)) : NULL; // without memory: all dual quaternion
        if (dqs) {
            for (int g = 0; g < l->group_count; g++) {
                if (!l->gon[g]) continue;
                const Bone* b = &a->bones[l->gbone[g]];
                if (l->gon[g] == 2) {
                    const mat4* def = armature_bbone_deform_mats(a, l->gbone[g]);
                    for (int k = 0; k <= b->bbone_segments; k++) {
                        dq_from_mat(&dqs[l->gbase[g] + k], b->rest, def[k]);
                        if (lin) lin[l->gbase[g] + k] = def[k];
                    }
                } else {
                    dq_from_mat(&dqs[l->gbase[g]], b->rest, bone_deform_matrix(b));
                    if (lin) lin[l->gbase[g]] = bone_deform_matrix(b);
                }
            }
            DqJob job = { m, l, dqs, to_arm, rel, in, out, m->vert_count, DEFORM_CHUNK, lin, lin ? blend : NULL };
            int chunks = (int)((m->vert_count + DEFORM_CHUNK - 1) / DEFORM_CHUNK);
            if (m->vert_count > DEFORM_PARALLEL_VERTS) tl_parallel_for(chunks, deform_dq_chunk, &job);
            else for (int c = 0; c < chunks; c++) deform_dq_chunk(&job, c);
            free(dqs);
            free(lin);
            return;
        }
        free(lin);
    }
    float (*mats)[12] = l ? malloc(sizeof *mats * (l->mat_count ? l->mat_count : 1)) : NULL;
    if (!mats) {
        if (out != in) memcpy(out, in, sizeof *out * m->vert_count);
        return;
    }
    armature_deform_matrices(a, rel, l, mats);
    DeformJob job = { m, l, (const float(*)[12])mats, in, out, m->vert_count, DEFORM_CHUNK };
    int chunks = (int)((m->vert_count + DEFORM_CHUNK - 1) / DEFORM_CHUNK);
    if (m->vert_count > DEFORM_PARALLEL_VERTS) tl_parallel_for(chunks, deform_chunk, &job);
    else for (int c = 0; c < chunks; c++) deform_chunk(&job, c);
    free(mats);
}

void armature_deform_from_ex(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out, bool preserve_volume) {
    deform_from(a, rel, m, in, out, preserve_volume, NULL);
}

void armature_deform_from_dq(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out, const float* blend) {
    deform_from(a, rel, m, in, out, true, blend);
}

void armature_deform_from(const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out) {
    armature_deform_from_ex(a, rel, m, in, out, false);
}

// ---------------------------------------------------------------------------
// Ctrl+P weights: envelopes and bone heat
// ---------------------------------------------------------------------------

static vec3 closest_on_segment(vec3 p, vec3 a, vec3 b) {
    vec3 d = v3_sub(b, a);
    float l2 = v3_dot(d, d);
    float t = l2 > 1e-12f ? clampf(v3_dot(v3_sub(p, a), d) / l2, 0.0f, 1.0f) : 0.0f;
    return v3_add(a, v3_scale(d, t));
}

// Blender's distfactor_to_bone: 1 inside the bone's radius (interpolated head to tail), falling off over dist.
static float envelope_factor(vec3 p, vec3 b1, vec3 b2, float rad1, float rad2, float rdist) {
    vec3 bd = v3_sub(b2, b1);
    float l = v3_len(bd);
    if (l > 0.0f) bd = v3_scale(bd, 1.0f / l);
    vec3 pd = v3_sub(p, b1);
    float a = v3_dot(bd, pd), hsqr = v3_dot(pd, pd), dist_sq, rad;
    if (a < 0.0f) {
        dist_sq = hsqr;
        rad = rad1;
    } else if (a > l) {
        vec3 e = v3_sub(p, b2);
        dist_sq = v3_dot(e, e);
        rad = rad2;
    } else {
        dist_sq = hsqr - a * a;
        float t = l != 0.0f ? a / l : 0.0f;
        rad = t * rad2 + (1.0f - t) * rad1;
    }
    if (dist_sq < rad * rad) return 1.0f;
    float lim = (rad + rdist) * (rad + rdist);
    if (rdist == 0.0f || dist_sq >= lim) return 0.0f;
    float d = sqrtf(dist_sq) - rad;
    return 1.0f - (d * d) / (rdist * rdist);
}

// --- A small BVH over the mesh triangles for the heat's visibility rays -----------------------------------------

typedef struct HNode {
    vec3 lo, hi;
    int left, count; // leaf: count triangles from tri index left; inner: children left, left + 1
} HNode;

typedef struct HBvh {
    HNode* nodes;
    int node_count;
    uint32_t* tri;    // triangle order
    const vec3* p;    // points
    const uint32_t (*t)[3];
} HBvh;

static void hbvh_bounds(const HBvh* h, int first, int count, vec3* lo, vec3* hi) {
    *lo = v3(1e30f, 1e30f, 1e30f);
    *hi = v3(-1e30f, -1e30f, -1e30f);
    for (int i = first; i < first + count; i++)
        for (int k = 0; k < 3; k++) {
            vec3 q = h->p[h->t[h->tri[i]][k]];
            *lo = v3_min(*lo, q);
            *hi = v3_max(*hi, q);
        }
}

static void hbvh_build(HBvh* h, int node, int first, int count) {
    HNode* nd = &h->nodes[node];
    hbvh_bounds(h, first, count, &nd->lo, &nd->hi);
    if (count <= 4) {
        nd->left = first;
        nd->count = count;
        return;
    }
    vec3 ext = v3_sub(nd->hi, nd->lo);
    int axis = ext.x > ext.y ? (ext.x > ext.z ? 0 : 2) : (ext.y > ext.z ? 1 : 2);
    float mid = 0.5f * (v3_get(nd->lo, axis) + v3_get(nd->hi, axis));
    int i = first, j = first + count - 1;
    while (i <= j) { // partition by centroid
        const uint32_t* t = h->t[h->tri[i]];
        float c = (v3_get(h->p[t[0]], axis) + v3_get(h->p[t[1]], axis) + v3_get(h->p[t[2]], axis)) / 3.0f;
        if (c < mid) i++;
        else {
            uint32_t tmp = h->tri[i];
            h->tri[i] = h->tri[j];
            h->tri[j--] = tmp;
        }
    }
    int left_count = i - first;
    if (left_count == 0 || left_count == count) left_count = count / 2; // all on one side: split in the middle
    int l = h->node_count;
    h->node_count += 2;
    nd = &h->nodes[node];
    nd->left = l;
    nd->count = 0;
    hbvh_build(h, l, first, left_count);
    hbvh_build(h, l + 1, first + left_count, count - left_count);
}

static bool seg_box(vec3 o, vec3 inv, float tmax, vec3 lo, vec3 hi) {
    float t0 = 0.0f, t1 = tmax;
    for (int a = 0; a < 3; a++) {
        float ta = (v3_get(lo, a) - v3_get(o, a)) * v3_get(inv, a), tb = (v3_get(hi, a) - v3_get(o, a)) * v3_get(inv, a);
        if (ta > tb) { float t = ta; ta = tb; tb = t; }
        t0 = ta > t0 ? ta : t0;
        t1 = tb < t1 ? tb : t1;
        if (t0 > t1) return false;
    }
    return true;
}

// Does the segment o + d * t, 0 < t < 1, cross a triangle that doesn't use vertex skip?
static bool hbvh_blocked(const HBvh* h, vec3 o, vec3 d, uint32_t skip) {
    if (!h->node_count) return false;
    vec3 inv = v3(1.0f / (fabsf(d.x) > 1e-20f ? d.x : 1e-20f), 1.0f / (fabsf(d.y) > 1e-20f ? d.y : 1e-20f),
                  1.0f / (fabsf(d.z) > 1e-20f ? d.z : 1e-20f));
    int stack[64], sp = 0;
    stack[sp++] = 0;
    while (sp) {
        const HNode* nd = &h->nodes[stack[--sp]];
        if (!seg_box(o, inv, 1.0f, nd->lo, nd->hi)) continue;
        if (nd->count == 0) {
            if (sp + 2 <= 64) {
                stack[sp++] = nd->left;
                stack[sp++] = nd->left + 1;
            }
            continue;
        }
        for (int i = nd->left; i < nd->left + nd->count; i++) {
            const uint32_t* t = h->t[h->tri[i]];
            if (t[0] == skip || t[1] == skip || t[2] == skip) continue;
            vec3 v0 = h->p[t[0]], e1 = v3_sub(h->p[t[1]], v0), e2 = v3_sub(h->p[t[2]], v0);
            vec3 pv = v3_cross(d, e2);
            float det = v3_dot(e1, pv);
            if (fabsf(det) < 1e-20f) continue;
            float id = 1.0f / det;
            vec3 tv = v3_sub(o, v0);
            float u = v3_dot(tv, pv) * id;
            if (u < 0.0f || u > 1.0f) continue;
            vec3 qv = v3_cross(tv, e1);
            float v = v3_dot(d, qv) * id;
            if (v < 0.0f || u + v > 1.0f) continue;
            float tt = v3_dot(e2, qv) * id;
            if (tt > 1e-5f && tt < 1.0f - 1e-5f) return true;
        }
    }
    return false;
}

// --- Heat system: (L + A H) x = A H p, L the cotangent Laplacian, A the vertex areas, H the heat from the closest
// bones. Blender solves L x = H (p - x) per bone; scaling its rows by the area makes the matrix symmetric for CG.

typedef struct HeatSystem {
    uint32_t n;
    uint32_t* row;   // CSR of the off-diagonal weights
    uint32_t* col;
    float* w;
    float* diag;     // L_ii + A_i H_i
    float* ah;       // A_i H_i
    float* p;        // 1 / number of closest visible bones
    int* closest;    // per vertex: up to HEAT_CLOSEST bones (-1 ends)
    float* mind;     // per vertex: heat distance to the closest bone
} HeatSystem;

#define HEAT_CLOSEST 4
#define HEAT_MAX_THREADS 32

// Automatic weights as a job: the inputs are copied when it starts, so the scene may change while it runs (the app
// runs big meshes in the background). Progress counts the vertex blocks of the heat sources, then the bones solved.
struct WeightJob {
    int nb;
    vec3 *head, *tail;                  // deform bones, armature space
    char (*name)[TL_BONE_NAME_LEN];
    uint32_t n;
    vec3* p;                            // vertices, armature space
    uint32_t face_count;
    uint32_t *face_start, *face_size, *loops;
    float** x;                          // nb x n: the weights (limited, summing to 1 per vertex)
    bool ok;
    volatile int32_t done, total;       // progress units
    volatile int32_t cancel, finished;
    TlThread* thread;
    // Shared by the workers while the job runs
    HeatSystem hs;
    const HBvh* bvh;
    const vec3* vn;
    float* area;
    volatile int32_t next;              // next work item (vertex block or bone)
};

// Runs fn on `threads` threads (the caller is one of them): fn pulls its work from the job's atomic counter.
static void heat_parallel(int (*fn)(void*), WeightJob* j, int threads) {
    TlThread* th[HEAT_MAX_THREADS] = { 0 };
    for (int k = 1; k < threads; k++) th[k] = tl_thread_start(fn, j);
    fn(j);
    for (int k = 1; k < threads; k++)
        if (th[k]) tl_thread_join(th[k]);
}

static int heat_threads(void) {
    int t = tl_cpu_count();
    return t < 1 ? 1 : (t > HEAT_MAX_THREADS ? HEAT_MAX_THREADS : t);
}

#define HEAT_BLOCK 2048

static float heat_bone_distance(const WeightJob* j, uint32_t i, int b, bool facing) {
    vec3 c = closest_on_segment(j->p[i], j->head[b], j->tail[b]);
    vec3 d = v3_sub(j->p[i], c);
    float dl = v3_len(d);
    if (!facing) return dl;
    float cosine = dl > 1e-12f ? v3_dot(v3_scale(d, 1.0f / dl), j->vn[i]) : 1.0f;
    return dl / (0.5f * (cosine + 1.001f)); // grown when the normal faces away (Blender's heat_source_distance)
}

// Heat of vertex i: from its closest bones (several when tied), those it sees when visible is set. A piece hidden
// from every bone (visible false) takes the bones closest in plain distance: which way its faces look says nothing.
static void heat_vertex(WeightJob* j, uint32_t i, float* dist, bool visible) {
    HeatSystem* hs = &j->hs;
    float mind = 1e30f;
    for (int b = 0; b < j->nb; b++) {
        dist[b] = heat_bone_distance(j, i, b, visible);
        if (dist[b] < mind) mind = dist[b];
    }
    int nc = 0;
    for (int b = 0; b < j->nb && nc < HEAT_CLOSEST; b++) {
        if (dist[b] > mind * (1.0f + 1e-4f)) continue;
        vec3 c = closest_on_segment(j->p[i], j->head[b], j->tail[b]);
        if (visible && hbvh_blocked(j->bvh, j->p[i], v3_sub(c, j->p[i]), i)) continue;
        hs->closest[i * HEAT_CLOSEST + nc++] = b;
    }
    for (int k = nc; k < HEAT_CLOSEST; k++) hs->closest[i * HEAT_CLOSEST + k] = -1;
    hs->p[i] = nc ? 1.0f / (float)nc : 0.0f;
    hs->mind[i] = visible ? mind : 1e30f; // a hidden piece is in every bone's region
    float md = mind > 1e-4f ? mind : 1e-4f;
    hs->ah[i] = j->area[i] * (nc ? (float)nc / (md * md) : 0.0f);
}

static int heat_sources_worker(void* arg) {
    WeightJob* j = arg;
    float* dist = malloc(sizeof *dist * (size_t)(j->nb ? j->nb : 1));
    if (!dist) return 0;
    for (;;) {
        int32_t blk = tl_atomic_add(&j->next, 1) - 1;
        uint32_t i0 = (uint32_t)blk * HEAT_BLOCK;
        if (i0 >= j->n || tl_atomic_load(&j->cancel)) break;
        uint32_t i1 = i0 + HEAT_BLOCK < j->n ? i0 + HEAT_BLOCK : j->n;
        for (uint32_t i = i0; i < i1; i++) heat_vertex(j, i, dist, true);
        tl_atomic_add(&j->done, 1);
    }
    free(dist);
    return 0;
}

static void heat_mul(const HeatSystem* hs, const uint32_t* act, uint32_t na, const float* x, float* y) {
    for (uint32_t a = 0; a < na; a++) {
        uint32_t i = act[a];
        float s = hs->diag[i] * x[i];
        for (uint32_t k = hs->row[i]; k < hs->row[i + 1]; k++) s -= hs->w[k] * x[hs->col[k]];
        y[i] = s;
    }
}

// Heat reaches only so far from a bone: a vertex HEAT_REACH times farther from it than from its closest bone gets a
// weight far under heat_limit's cut. Each bone is solved on its own region (zero outside), which is a small part of
// a mesh with many bones. Measured on a 51 k vertex tube with 24 bones (bench-weights): 0.005 at most from the
// solve over the whole mesh, 3.7x faster (6: 0.005, 4: 0.033, 8: 0.0006).
#define HEAT_REACH 6.0f

// One bone: Jacobi-preconditioned conjugate gradients on its region, from the right-hand side scaled by the
// diagonal. A relative residual of 1e-5 is far below what the weights show (heat_limit drops everything under 0.025).
static void heat_solve(WeightJob* j, int bone, float* b, float* r, float* z, float* d, float* q, uint32_t* act) {
    const HeatSystem* hs = &j->hs;
    uint32_t n = hs->n, na = 0;
    float* x = j->x[bone];
    memset(x, 0, sizeof *x * n);
    bool any = false;
    for (uint32_t i = 0; i < n; i++) {
        b[i] = 0.0f;
        for (int k = 0; k < HEAT_CLOSEST && hs->closest[i * HEAT_CLOSEST + k] >= 0; k++)
            if (hs->closest[i * HEAT_CLOSEST + k] == bone) {
                b[i] = hs->ah[i] * hs->p[i];
                any = true;
            }
        if (b[i] > 0.0f || heat_bone_distance(j, i, bone, true) <= HEAT_REACH * hs->mind[i]) act[na++] = i;
    }
    if (!any) return;
    // Outside the region every vector stays 0 (the boundary condition).
    for (uint32_t i = 0; i < n; i++) r[i] = z[i] = d[i] = q[i] = 0.0f;
    for (uint32_t a = 0; a < na; a++) {
        uint32_t i = act[a];
        x[i] = hs->diag[i] > 0.0f ? b[i] / hs->diag[i] : 0.0f;
    }
    heat_mul(hs, act, na, x, q);
    double bb = 0.0, rz = 0.0, rr = 0.0;
    for (uint32_t a = 0; a < na; a++) {
        uint32_t i = act[a];
        r[i] = b[i] - q[i];
        z[i] = hs->diag[i] > 0.0f ? r[i] / hs->diag[i] : r[i];
        d[i] = z[i];
        rz += (double)r[i] * z[i];
        rr += (double)r[i] * r[i];
        bb += (double)b[i] * b[i];
    }
    int max_iter = na < 2000 ? 2000 : (int)(na > 20000 ? 20000 : na);
    for (int it = 0; it < max_iter && rr > bb * 1e-10; it++) {
        if ((it & 63) == 63 && tl_atomic_load(&j->cancel)) return;
        heat_mul(hs, act, na, d, q);
        double dq = 0.0;
        for (uint32_t a = 0; a < na; a++) dq += (double)d[act[a]] * q[act[a]];
        if (dq <= 0.0) break;
        float alpha = (float)(rz / dq);
        double rz2 = 0.0;
        rr = 0.0;
        for (uint32_t a = 0; a < na; a++) {
            uint32_t i = act[a];
            x[i] += alpha * d[i];
            r[i] -= alpha * q[i];
            z[i] = hs->diag[i] > 0.0f ? r[i] / hs->diag[i] : r[i];
            rz2 += (double)r[i] * z[i];
            rr += (double)r[i] * r[i];
        }
        float beta = (float)(rz2 / (rz > 0.0 ? rz : 1e-30));
        rz = rz2;
        for (uint32_t a = 0; a < na; a++) d[act[a]] = z[act[a]] + beta * d[act[a]];
    }
}

static int heat_solve_worker(void* arg) {
    WeightJob* j = arg;
    size_t n = j->n;
    float* buf = malloc(sizeof *buf * n * 5);
    uint32_t* act = malloc(sizeof *act * n);
    for (;;) {
        int32_t bone = tl_atomic_add(&j->next, 1) - 1;
        if (!buf || !act || bone >= j->nb || tl_atomic_load(&j->cancel)) break;
        heat_solve(j, bone, buf, buf + n, buf + 2 * n, buf + 3 * n, buf + 4 * n, act);
        tl_atomic_add(&j->done, 1);
    }
    free(buf);
    free(act);
    return 0;
}

// Blender's heat_limit_weight: tiny weights are dropped, the ones just above the limit fade in.
static float heat_limit(float w) {
    const float START = 0.05f, END = 0.025f;
    if (w < END) return 0.0f;
    if (w < START) return (w - END) / (START - END) * START;
    return w > 1.0f ? 1.0f : w;
}

static uint32_t uf_find(uint32_t* parent, uint32_t i) {
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

// Bone heat of the job's vertices: fills x[nb][n] (before the limit).
static bool heat_weights(WeightJob* j) {
    uint32_t n = j->n;
    int nb = j->nb;
    // Triangles (fan of every face) and their cotangent weights.
    uint32_t ntri = 0;
    for (uint32_t f = 0; f < j->face_count; f++) ntri += j->face_size[f] >= 3 ? j->face_size[f] - 2 : 0;
    uint32_t (*tri)[3] = malloc(sizeof *tri * (ntri ? ntri : 1));
    float* area = calloc(n, sizeof *area);
    vec3* vn = calloc(n, sizeof *vn);
    HeatSystem* hs = &j->hs;
    memset(hs, 0, sizeof *hs);
    hs->n = n;
    hs->diag = calloc(n, sizeof *hs->diag);
    hs->ah = calloc(n, sizeof *hs->ah);
    hs->p = calloc(n, sizeof *hs->p);
    hs->closest = malloc(sizeof *hs->closest * n * HEAT_CLOSEST);
    hs->mind = malloc(sizeof *hs->mind * (n ? n : 1));
    hs->row = calloc(n + 1, sizeof *hs->row);
    HBvh bvh = { 0 };
    bool ok = false;
    uint32_t (*edge)[2] = NULL;
    float* ew = NULL;
    uint32_t* comp = NULL;
    uint8_t* comp_lit = NULL;
    const vec3* p = j->p;
    if (!tri || !area || !vn || !hs->diag || !hs->ah || !hs->p || !hs->closest || !hs->mind || !hs->row) goto done;
    uint32_t t = 0;
    for (uint32_t f = 0; f < j->face_count; f++) {
        uint32_t s = j->face_start[f];
        for (uint32_t k = 1; k + 1 < j->face_size[f]; k++, t++) {
            tri[t][0] = j->loops[s];
            tri[t][1] = j->loops[s + k];
            tri[t][2] = j->loops[s + k + 1];
        }
    }
    // Edges with their summed weights: 0.5 * cot of the opposite angle in each triangle.
    edge = malloc(sizeof *edge * ntri * 3 + 1);
    ew = malloc(sizeof *ew * ntri * 3 + 1);
    if (!edge || !ew) goto done;
    for (t = 0; t < ntri; t++) {
        vec3 q[3] = { p[tri[t][0]], p[tri[t][1]], p[tri[t][2]] };
        vec3 c = v3_cross(v3_sub(q[1], q[0]), v3_sub(q[2], q[0]));
        float a2 = v3_len(c);
        for (int k = 0; k < 3; k++) {
            area[tri[t][k]] += a2 / 6.0f; // a third of the triangle's area
            vn[tri[t][k]] = v3_add(vn[tri[t][k]], c); // area-weighted normal
            vec3 u = v3_sub(q[(k + 1) % 3], q[k]), v = v3_sub(q[(k + 2) % 3], q[k]);
            float cr = v3_len(v3_cross(u, v));
            float cot = cr > 1e-12f ? v3_dot(u, v) / cr : 0.0f;
            uint32_t i = tri[t][(k + 1) % 3], jj = tri[t][(k + 2) % 3];
            edge[t * 3 + k][0] = i < jj ? i : jj;
            edge[t * 3 + k][1] = i < jj ? jj : i;
            ew[t * 3 + k] = 0.5f * cot;
        }
    }
    for (uint32_t i = 0; i < n; i++) vn[i] = v3_norm(vn[i]);
    // CSR: both directions of every edge, summing duplicates (sorted rows).
    uint32_t ne = ntri * 3;
    for (uint32_t e = 0; e < ne; e++) {
        hs->row[edge[e][0] + 1]++;
        hs->row[edge[e][1] + 1]++;
    }
    for (uint32_t i = 0; i < n; i++) hs->row[i + 1] += hs->row[i];
    hs->col = malloc(sizeof *hs->col * (hs->row[n] + 1));
    hs->w = malloc(sizeof *hs->w * (hs->row[n] + 1));
    uint32_t* fill = malloc(sizeof *fill * (n + 1));
    if (!hs->col || !hs->w || !fill) {
        free(fill);
        goto done;
    }
    memcpy(fill, hs->row, sizeof *fill * n);
    for (uint32_t e = 0; e < ne; e++)
        for (int s = 0; s < 2; s++) {
            uint32_t i = edge[e][s], jj = edge[e][1 - s], k = fill[i]++;
            hs->col[k] = jj;
            hs->w[k] = ew[e];
        }
    free(fill);
    // Merge duplicates in each row (the two triangles of an edge), keeping weights positive: obtuse triangles can
    // make one negative, which would break the solver.
    uint32_t wpos = 0, row_start = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a0 = row_start, a1 = hs->row[i + 1];
        row_start = a1;
        hs->row[i] = wpos;
        for (uint32_t k = a0; k < a1; k++) {
            uint32_t c = hs->col[k];
            float w = hs->w[k];
            uint32_t found = UINT32_MAX;
            for (uint32_t q = hs->row[i]; q < wpos; q++)
                if (hs->col[q] == c) { found = q; break; }
            if (found != UINT32_MAX) hs->w[found] += w;
            else {
                hs->col[wpos] = c;
                hs->w[wpos++] = w;
            }
        }
        for (uint32_t q = hs->row[i]; q < wpos; q++) {
            if (hs->w[q] < 1e-4f) hs->w[q] = 1e-4f;
            hs->diag[i] += hs->w[q];
        }
    }
    hs->row[n] = wpos;
    // Visibility BVH
    bvh.p = p;
    bvh.t = (const uint32_t(*)[3])tri;
    bvh.tri = malloc(sizeof *bvh.tri * (ntri ? ntri : 1));
    bvh.nodes = malloc(sizeof *bvh.nodes * (ntri * 2 + 1));
    if (!bvh.tri || !bvh.nodes) goto done;
    for (t = 0; t < ntri; t++) bvh.tri[t] = t;
    bvh.node_count = ntri ? 1 : 0;
    if (ntri) hbvh_build(&bvh, 0, 0, (int)ntri);
    // Heat sources, in vertex blocks over the cores: the closest bones each vertex sees.
    j->bvh = &bvh;
    j->vn = vn;
    j->area = area;
    tl_atomic_store(&j->next, 0);
    heat_parallel(heat_sources_worker, j, heat_threads());
    if (tl_atomic_load(&j->cancel)) goto done;
    // Pieces that see no bone at all (a separate eye, buttons, a part closed inside another) would get no weight:
    // they take the heat of their closest bones, visible or not.
    comp = malloc(sizeof *comp * (n ? n : 1));
    comp_lit = calloc(n ? n : 1, 1);
    if (comp && comp_lit) {
        for (uint32_t i = 0; i < n; i++) comp[i] = i;
        for (uint32_t i = 0; i < n; i++)
            for (uint32_t k = hs->row[i]; k < hs->row[i + 1]; k++) {
                uint32_t a = uf_find(comp, i), b = uf_find(comp, hs->col[k]);
                if (a != b) comp[a < b ? b : a] = a < b ? a : b;
            }
        for (uint32_t i = 0; i < n; i++)
            if (hs->closest[i * HEAT_CLOSEST] >= 0) comp_lit[uf_find(comp, i)] = 1;
        float* dist = malloc(sizeof *dist * (size_t)(nb ? nb : 1));
        for (uint32_t i = 0; i < n && dist; i++)
            if (!comp_lit[uf_find(comp, i)]) heat_vertex(j, i, dist, false);
        free(dist);
    }
    for (uint32_t i = 0; i < n; i++) hs->diag[i] += hs->ah[i];
    // One solve per bone (same matrix), the bones shared out over the cores.
    tl_atomic_store(&j->next, 0);
    heat_parallel(heat_solve_worker, j, nb < heat_threads() ? nb : heat_threads());
    ok = !tl_atomic_load(&j->cancel);
done:
    j->bvh = NULL;
    j->vn = NULL;
    j->area = NULL;
    free(tri);
    free(area);
    free(vn);
    free(edge);
    free(ew);
    free(comp);
    free(comp_lit);
    free(hs->row);
    free(hs->col);
    free(hs->w);
    free(hs->diag);
    free(hs->ah);
    free(hs->p);
    free(hs->closest);
    free(hs->mind);
    memset(hs, 0, sizeof *hs);
    free(bvh.tri);
    free(bvh.nodes);
    return ok;
}

// The job's thread: heat, then per vertex the limit and a sum of 1 (a vertex left with no weight at all goes wholly
// to its closest bone).
static int weight_job_run(void* arg) {
    WeightJob* j = arg;
    j->ok = j->nb > 0 && j->n > 0 && heat_weights(j);
    if (j->ok) {
        for (uint32_t i = 0; i < j->n; i++) {
            float sum = 0.0f;
            for (int b = 0; b < j->nb; b++) sum += (j->x[b][i] = heat_limit(j->x[b][i]));
            if (sum > 1e-6f) {
                for (int b = 0; b < j->nb; b++) j->x[b][i] /= sum;
                continue;
            }
            int best = 0;
            float bd = 1e30f;
            for (int b = 0; b < j->nb; b++) {
                float d = v3_len(v3_sub(j->p[i], closest_on_segment(j->p[i], j->head[b], j->tail[b])));
                if (d < bd) { bd = d; best = b; }
            }
            j->x[best][i] = 1.0f;
        }
    }
    tl_atomic_store(&j->finished, 1);
    return 0;
}

void weight_job_free(WeightJob* j) {
    if (!j) return;
    if (j->thread) {
        tl_atomic_store(&j->cancel, tl_atomic_load(&j->finished) ? 0 : 1);
        tl_thread_join(j->thread);
    }
    for (int b = 0; j->x && b < j->nb; b++) free(j->x[b]);
    free(j->x);
    free(j->head);
    free(j->tail);
    free(j->name);
    free(j->p);
    free(j->face_start);
    free(j->face_size);
    free(j->loops);
    free(j);
}

WeightJob* weight_job_start(const Armature* a, mat4 rel, const Mesh* m) {
    WeightJob* j = calloc(1, sizeof *j);
    mat4 to_arm; // mesh object space -> armature space (the bones' rest pose lives there)
    if (!j || !mat4_inverse(rel, &to_arm)) {
        free(j);
        return NULL;
    }
    for (int b = 0; b < a->bone_count; b++) j->nb += a->bones[b].deform ? 1 : 0;
    j->n = m->vert_count;
    j->face_count = m->face_count;
    size_t nb = (size_t)(j->nb ? j->nb : 1), n = j->n ? j->n : 1, fc = m->face_count ? m->face_count : 1;
    j->head = malloc(sizeof *j->head * nb);
    j->tail = malloc(sizeof *j->tail * nb);
    j->name = malloc(sizeof *j->name * nb);
    j->x = calloc(nb, sizeof *j->x);
    j->p = malloc(sizeof *j->p * n);
    j->face_start = malloc(sizeof *j->face_start * fc);
    j->face_size = malloc(sizeof *j->face_size * fc);
    j->loops = malloc(sizeof *j->loops * (m->loop_count ? m->loop_count : 1));
    bool ok = j->head && j->tail && j->name && j->x && j->p && j->face_start && j->face_size && j->loops;
    for (int b = 0; ok && b < j->nb; b++) ok = (j->x[b] = malloc(sizeof **j->x * n)) != NULL;
    if (!ok) {
        weight_job_free(j);
        return NULL;
    }
    for (int b = 0, k = 0; b < a->bone_count; b++) {
        if (!a->bones[b].deform) continue;
        j->head[k] = a->bones[b].head;
        j->tail[k] = a->bones[b].tail;
        snprintf(j->name[k], TL_BONE_NAME_LEN, "%s", a->bones[b].name);
        k++;
    }
    for (uint32_t i = 0; i < j->n; i++) j->p[i] = mat4_mul_point(to_arm, m->co[i]);
    memcpy(j->face_start, m->face_start, sizeof *j->face_start * m->face_count);
    memcpy(j->face_size, m->face_size, sizeof *j->face_size * m->face_count);
    memcpy(j->loops, m->loops, sizeof *j->loops * m->loop_count);
    j->total = (int32_t)((j->n + HEAT_BLOCK - 1) / HEAT_BLOCK) + j->nb;
    j->thread = tl_thread_start(weight_job_run, j);
    if (!j->thread) weight_job_run(j); // no thread: right here
    return j;
}

bool weight_job_done(WeightJob* j) { return !j || tl_atomic_load(&j->finished) != 0; }

float weight_job_progress(WeightJob* j) {
    if (!j || j->total <= 0) return 1.0f;
    float f = (float)tl_atomic_load(&j->done) / (float)j->total;
    return f < 0.0f ? 0.0f : (f > 1.0f ? 1.0f : f);
}

void weight_job_cancel(WeightJob* j) {
    if (j) tl_atomic_store(&j->cancel, 1);
}

int weight_job_apply(WeightJob* j, Mesh* m) {
    if (!j) return 0;
    if (j->thread) {
        tl_thread_join(j->thread);
        j->thread = NULL;
    }
    if (m->vert_count != j->n) return 0;
    for (int b = 0; b < j->nb; b++) {
        int g = mesh_vgroup_find(m, j->name[b]);
        if (g < 0) g = mesh_vgroup_add(m, j->name[b]);
        if (g < 0 || !j->ok) continue;
        for (uint32_t i = 0; i < j->n; i++) mesh_set_weight(m, g, i, j->x[b][i]);
    }
    mesh_weights_changed(m);
    return j->ok ? j->nb : 0;
}

WeightOutcome weight_job_outcome(const WeightJob* j, int filled, bool mesh_changed) {
    if (mesh_changed) return WEIGHT_OUTCOME_MESH_CHANGED;
    if (filled > 0) return WEIGHT_OUTCOME_OK;
    if (j && j->nb == 0) return WEIGHT_OUTCOME_NO_DEFORM_BONE;
    if (j && j->n == 0) return WEIGHT_OUTCOME_NO_VERTS;
    return WEIGHT_OUTCOME_FAILED;
}

const char* weight_outcome_msg(WeightOutcome o) {
    switch (o) {
    case WEIGHT_OUTCOME_OK: return NULL;
    case WEIGHT_OUTCOME_MESH_CHANGED: return N_("Pesos automáticos de %s descartados: a malha mudou");
    case WEIGHT_OUTCOME_NO_DEFORM_BONE:
        return N_("Pesos automáticos falharam em %s: nenhum osso com Deformar (aba Osso). Ligue e defina o pai de novo");
    case WEIGHT_OUTCOME_NO_VERTS: return N_("Pesos automáticos falharam em %s: a malha não tem vértices");
    default: return N_("Pesos automáticos falharam em %s: confira as faces da malha e o Deformar dos ossos");
    }
}

int armature_create_weights(const Armature* a, mat4 rel, Mesh* m, WeightMethod method) {
    if (method == WEIGHTS_AUTO) {
        WeightJob* j = weight_job_start(a, rel, m);
        int nb = j ? j->nb : 0;
        weight_job_apply(j, m); // waits for it
        weight_job_free(j);
        return nb;
    }
    int nb = 0;
    int* db = malloc(sizeof *db * (size_t)(a->bone_count ? a->bone_count : 1));
    if (!db) return 0;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].deform) db[nb++] = b;
    uint32_t n = m->vert_count;
    mat4 to_arm;
    bool envelope = method == WEIGHTS_ENVELOPE && n && nb && mat4_inverse(rel, &to_arm);
    for (int b = 0; b < nb; b++) {
        const Bone* bone = &a->bones[db[b]];
        int g = mesh_vgroup_find(m, bone->name);
        if (g < 0) g = mesh_vgroup_add(m, bone->name);
        if (g < 0 || !envelope) continue;
        for (uint32_t i = 0; i < n; i++)
            mesh_set_weight(m, g, i, envelope_factor(mat4_mul_point(to_arm, m->co[i]), bone->head, bone->tail, bone->rad_head,
                                                     bone->rad_tail, bone->env_dist) * bone->env_weight);
    }
    mesh_weights_changed(m);
    free(db);
    return nb;
}

// X-axis symmetry of armatures: bone pairs and their rest symmetry, the X-Axis Mirror of Edit Mode, the mirrored pose
// channels of Pose Mode, Symmetrize, Auto-Name and Flip Names (Blender's armature_symmetrize_exec,
// transform_armature_mirror_update, pose_transform_mirror_update and bone_autoside_name).
#include "armature_mirror.h"
#include "bone_shape.h"
#include "channel_set.h"
#include "nla.h"
#include "rig.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MIRROR_EPS 1e-4f

static vec3 flip_x(vec3 p) { return v3(-p.x, p.y, p.z); }

// ---------------------------------------------------------------------------
// Pairs and the channel conversion
// ---------------------------------------------------------------------------

// Rotation part of a bone's rest (3x3, column major).
static void rest_rot(const Bone* b, float r[9]) {
    mat4 m = bone_rest_matrix(b->head, b->tail, b->roll);
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < 3; k++) r[c * 3 + k] = m.m[c * 4 + k];
}

// C = R_to^T * F * R_from (F = diag(-1, 1, 1)).
static void conv_matrix(const Bone* from, const Bone* to, float c[9]) {
    float rf[9], rt[9];
    rest_rot(from, rf);
    rest_rot(to, rt);
    for (int col = 0; col < 3; col++) {
        float fx = -rf[col * 3 + 0], fy = rf[col * 3 + 1], fz = rf[col * 3 + 2]; // F * column of R_from
        for (int row = 0; row < 3; row++)
            c[col * 3 + row] = rt[row * 3 + 0] * fx + rt[row * 3 + 1] * fy + rt[row * 3 + 2] * fz;
    }
}

static bool conv_is_flip(const float c[9]) {
    static const float F[9] = { -1, 0, 0, 0, 1, 0, 0, 0, 1 };
    for (int i = 0; i < 9; i++)
        if (fabsf(c[i] - F[i]) > MIRROR_EPS) return false;
    return true;
}

bool arm_mirror_rest_symmetric(const Bone* a, const Bone* b) {
    vec3 dh = v3_sub(flip_x(a->head), b->head), dt = v3_sub(flip_x(a->tail), b->tail);
    if (v3_len(dh) > MIRROR_EPS || v3_len(dt) > MIRROR_EPS) return false;
    float c[9];
    conv_matrix(a, b, c);
    return conv_is_flip(c);
}

void arm_mirror_map_free(ArmMirrorMap* m) {
    free(m->pair);
    free(m->symmetric);
    free(m->conv);
    memset(m, 0, sizeof *m);
}

void arm_mirror_map_build(ArmMirrorMap* m, const Armature* a) {
    arm_mirror_map_free(m);
    int n = a->bone_count;
    m->pair = malloc(sizeof *m->pair * (size_t)(n ? n : 1));
    m->symmetric = malloc((size_t)(n ? n : 1));
    m->conv = malloc(sizeof *m->conv * (size_t)(n ? n : 1));
    if (!m->pair || !m->symmetric || !m->conv) {
        arm_mirror_map_free(m);
        return;
    }
    m->count = n;
    // Names are looked up in a hash table: O(n) for big rigs instead of a search per bone.
    int cap = 16;
    while (cap < n * 2) cap *= 2;
    int* table = malloc(sizeof *table * (size_t)cap);
    if (table) {
        for (int i = 0; i < cap; i++) table[i] = -1;
        for (int b = 0; b < n; b++) {
            uint32_t h = 2166136261u;
            for (const char* p = a->bones[b].name; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            uint32_t i = h & (uint32_t)(cap - 1);
            while (table[i] >= 0) i = (i + 1) & (uint32_t)(cap - 1);
            table[i] = b;
        }
    }
    for (int b = 0; b < n; b++) {
        char name[TL_BONE_NAME_LEN];
        bone_mirror_name(a->bones[b].name, name, sizeof name);
        int p = b;
        if (strcmp(name, a->bones[b].name) != 0) {
            p = -1;
            if (table) {
                uint32_t h = 2166136261u;
                for (const char* q = name; *q; q++) h = (h ^ (uint8_t)*q) * 16777619u;
                for (uint32_t i = h & (uint32_t)(cap - 1); table[i] >= 0; i = (i + 1) & (uint32_t)(cap - 1))
                    if (strcmp(a->bones[table[i]].name, name) == 0) {
                        p = table[i];
                        break;
                    }
            } else {
                p = armature_find_bone(a, name);
            }
        }
        m->pair[b] = p;
        if (p >= 0) conv_matrix(&a->bones[b], &a->bones[p], m->conv[b]);
        else memcpy(m->conv[b], (float[9]) { -1, 0, 0, 0, 1, 0, 0, 0, 1 }, sizeof m->conv[b]);
        m->symmetric[b] = conv_is_flip(m->conv[b]) ? 1 : 0;
    }
    free(table);
}

static uint64_t arm_hash(const Armature* a) {
    uint64_t h = 1469598103934665603ull;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        for (const char* p = bone->name; *p; p++) h = (h ^ (uint8_t)*p) * 1099511628211ull;
        const float v[7] = { bone->head.x, bone->head.y, bone->head.z, bone->tail.x, bone->tail.y, bone->tail.z, bone->roll };
        const uint8_t* bytes = (const uint8_t*)v;
        for (size_t i = 0; i < sizeof v; i++) h = (h ^ bytes[i]) * 1099511628211ull;
        h = (h ^ (uint64_t)(uint32_t)bone->parent) * 1099511628211ull;
    }
    return h;
}

const ArmMirrorMap* armature_mirror_map(const Armature* a) {
    // A few armatures at once (the posed one, an AnimGraph's...), the least recently built replaced.
    static ArmMirrorMap cache[4];
    static int next;
    uint64_t h = arm_hash(a);
    for (int i = 0; i < 4; i++)
        if (cache[i].arm == a && cache[i].revision == a->revision && cache[i].hash == h && cache[i].count == a->bone_count)
            return &cache[i];
    ArmMirrorMap* m = &cache[next];
    next = (next + 1) % 4;
    arm_mirror_map_build(m, a);
    m->arm = a;
    m->revision = a->revision;
    m->hash = h;
    return m;
}

static void mat3_from_quat(const float q[4], float r[9]) {
    mat4 m = mat4_from_quat(q);
    for (int c = 0; c < 3; c++)
        for (int k = 0; k < 3; k++) r[c * 3 + k] = m.m[c * 4 + k];
}

void arm_mirror_channel(const ArmMirrorMap* m, int from, vec3* loc, float quat[4], vec3* scale, const float* hint) {
    if (from < 0 || from >= m->count) return;
    if (m->symmetric[from]) { // Blender's rule (pose_transform_mirror_update: flip * channel * flip)
        if (loc) loc->x = -loc->x;
        if (quat) {
            quat[2] = -quat[2];
            quat[3] = -quat[3];
        }
    } else {
        const float* c = m->conv[from];
        if (loc) {
            vec3 l = *loc;
            *loc = v3(c[0] * l.x + c[3] * l.y + c[6] * l.z, c[1] * l.x + c[4] * l.y + c[7] * l.z,
                      c[2] * l.x + c[5] * l.y + c[8] * l.z);
        }
        if (quat) {
            float r[9], cr[9];
            quat_normalize(quat);
            mat3_from_quat(quat, r);
            for (int col = 0; col < 3; col++) // C * R
                for (int row = 0; row < 3; row++)
                    cr[col * 3 + row] = c[row] * r[col * 3] + c[3 + row] * r[col * 3 + 1] + c[6 + row] * r[col * 3 + 2];
            mat4 out = mat4_identity();
            for (int col = 0; col < 3; col++) // (C R) C^T
                for (int row = 0; row < 3; row++)
                    out.m[col * 4 + row] = cr[row] * c[col] + cr[3 + row] * c[3 + col] + cr[6 + row] * c[6 + col];
            quat_from_mat4(out, quat);
        }
        if (scale) { // exact when C permutes the axes (with signs) and for a uniform scale; blended in between
            vec3 s = v3_mul(*scale, *scale);
            *scale = v3(sqrtf(c[0] * c[0] * s.x + c[3] * c[3] * s.y + c[6] * c[6] * s.z),
                        sqrtf(c[1] * c[1] * s.x + c[4] * c[4] * s.y + c[7] * c[7] * s.z),
                        sqrtf(c[2] * c[2] * s.x + c[5] * c[5] * s.y + c[8] * c[8] * s.z));
        }
    }
    if (quat && hint && quat[0] * hint[0] + quat[1] * hint[1] + quat[2] * hint[2] + quat[3] * hint[3] < 0.0f)
        for (int k = 0; k < 4; k++) quat[k] = -quat[k];
}

// ---------------------------------------------------------------------------
// Edit Mode
// ---------------------------------------------------------------------------

void armature_edit_mirror_update(Armature* a, const uint8_t* moved, int prefer) {
    const ArmMirrorMap* map = armature_mirror_map(a);
    int n = a->bone_count < map->count ? a->bone_count : map->count;
    for (int b = 0; b < n; b++) {
        int m = map->pair[b];
        if (!moved[b] || m < 0 || m == b) continue;
        if (moved[m] && !(b == prefer || (m != prefer && b < m))) continue; // the other bone of the pair leads
        const Bone* src = &a->bones[b];
        Bone* dst = &a->bones[m];
        if (moved[b] & 2) {
            dst->tail = flip_x(src->tail);
            dst->rad_tail = src->rad_tail;
            for (int c = 0; c < a->bone_count; c++) // connected children of the mirror stay on its tail
                if (a->bones[c].parent == m && a->bones[c].connected) {
                    a->bones[c].head = dst->tail;
                    a->bones[c].rad_head = dst->rad_tail;
                }
        }
        if (moved[b] & 1) {
            dst->head = flip_x(src->head);
            dst->rad_head = src->rad_head;
            int p = dst->parent;
            if (dst->connected && p >= 0 && p < a->bone_count) a->bones[p].tail = dst->head;
        }
        if ((moved[b] & 3) == 3) {
            dst->env_dist = src->env_dist;
            dst->env_weight = src->env_weight;
        }
        dst->roll = -src->roll;
    }
}

int armature_select_mirrored(Armature* a, bool edit) {
    const ArmMirrorMap* map = armature_mirror_map(a);
    int n = a->bone_count < map->count ? a->bone_count : map->count, added = 0;
    // Flags first: a pair selects both ways without chains (the mirror of a mirror is the bone itself).
    uint8_t stack[256];
    uint8_t* sel = n <= 256 ? stack : malloc((size_t)n);
    if (!sel) return 0;
    for (int b = 0; b < n; b++) {
        const Bone* bone = &a->bones[b];
        sel[b] = (uint8_t)((bone->select ? 1 : 0) | (edit && bone->select_head ? 2 : 0) | (edit && bone->select_tail ? 4 : 0));
    }
    for (int b = 0; b < n; b++) {
        int m = map->pair[b];
        if (!sel[b] || m < 0 || m == b || a->bones[m].hide) continue;
        Bone* dst = &a->bones[m];
        if ((sel[b] & 1) && !dst->select) {
            dst->select = true;
            added++;
        }
        if (edit) {
            if (sel[b] & 2) dst->select_head = true;
            if (sel[b] & 4) dst->select_tail = true;
        }
    }
    if (sel != stack) free(sel);
    return added;
}

static bool name_used(const Armature* a, const char* name) { return armature_find_bone(a, name) >= 0; }

void armature_pair_names(const Armature* a, const char* name, char* out, char* out_mirror) {
    char stem[TL_BONE_NAME_LEN], cand[TL_BONE_NAME_LEN], mir[TL_BONE_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", name && name[0] ? name : "Bone");
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 2] <= '9' && stem[len - 1] >= '0' && stem[len - 1] <= '9')
        stem[len - 4] = '\0';
    snprintf(cand, sizeof cand, "%s", stem);
    for (int n = 1; n < 100000; n++) {
        bone_mirror_name(cand, mir, sizeof mir);
        if (!name_used(a, cand) && !name_used(a, mir)) break;
        snprintf(cand, sizeof cand, "%s.%03d", stem, n);
    }
    snprintf(out, TL_BONE_NAME_LEN, "%s", cand);
    bone_mirror_name(cand, out_mirror, TL_BONE_NAME_LEN);
}

// A connected child of bone p from its tail, like the bones of armature_extrude.
static int extrude_from(Armature* a, int p, const char* name, float roll) {
    vec3 t = a->bones[p].tail;
    bool deform = a->bones[p].deform;
    int nb = armature_add_bone(a, name, t, t); // zero length: the grab that follows gives it one
    if (nb < 0) return -1;
    Bone* b = &a->bones[nb];
    snprintf(b->name, sizeof b->name, "%s", name); // the pair's names were chosen free
    b->parent = p;
    b->connected = true;
    b->roll = roll;
    b->deform = deform;
    return nb;
}

int armature_extrude_mirrored(Armature* a, bool forked) {
    int n = a->bone_count, added = 0, last = -1;
    uint8_t* tails = malloc((size_t)(n ? n : 1));
    uint8_t* fresh = NULL;
    if (!tails) return 0;
    for (int b = 0; b < n; b++) tails[b] = a->bones[b].select_tail && !a->bones[b].hide;
    fresh = calloc((size_t)n * 3 + 8, 1); // new bones (at most two per tail) that end up selected
    if (!fresh) {
        free(tails);
        return 0;
    }
    for (int b = 0; b < n; b++) {
        if (!tails[b]) continue;
        char name[TL_BONE_NAME_LEN], mname[TL_BONE_NAME_LEN];
        float roll = a->bones[b].roll;
        if (forked) {
            char base[TL_BONE_NAME_LEN];
            snprintf(base, sizeof base, "%.60s_L", a->bones[b].name);
            armature_pair_names(a, base, name, mname);
            int l = extrude_from(a, b, name, roll), r = l >= 0 ? extrude_from(a, b, mname, -roll) : -1;
            if (l < 0 || r < 0) break;
            fresh[l] = 1;
            last = l;
            added += 2;
            continue;
        }
        int m = armature_mirror_bone(a, b);
        bool mirrored = m >= 0 && m != b && m < n && !tails[m];
        if (mirrored) armature_pair_names(a, a->bones[b].name, name, mname);
        else snprintf(name, sizeof name, "%s", a->bones[b].name);
        int nb;
        if (mirrored) {
            nb = extrude_from(a, b, name, roll);
            if (nb < 0 || extrude_from(a, m, mname, -roll) < 0) break;
            added += 2;
        } else {
            vec3 t = a->bones[b].tail;
            nb = armature_add_bone(a, name, t, t); // unique name from the parent's, as armature_extrude
            if (nb < 0) break;
            a->bones[nb].parent = b;
            a->bones[nb].connected = true;
            a->bones[nb].roll = roll;
            a->bones[nb].deform = a->bones[b].deform;
            added++;
        }
        fresh[nb] = 1;
        last = nb;
    }
    if (added) {
        for (int b = 0; b < a->bone_count; b++) {
            a->bones[b].select = a->bones[b].select_head = false;
            a->bones[b].select_tail = b >= n && fresh[b];
        }
        a->active = last;
    }
    free(tails);
    free(fresh);
    return added;
}

// ---------------------------------------------------------------------------
// Symmetrize
// ---------------------------------------------------------------------------

static float wrap_angle(float x) {
    while (x > TL_PI) x -= 2.0f * TL_PI;
    while (x < -TL_PI) x += 2.0f * TL_PI;
    return x;
}

static void mirror_target(const Armature* a, char* name, size_t cap) {
    if (!name[0]) return;
    char m[TL_BONE_NAME_LEN];
    bone_mirror_name(name, m, sizeof m);
    if (strcmp(m, name) != 0 && armature_find_bone(a, m) >= 0) snprintf(name, cap, "%s", m);
}

static void swap_negate(float* lo, float* hi) {
    float l = *lo, h = *hi;
    *lo = -h;
    *hi = -l;
}

// The X flip on both sides of a matrix (F M F): a bone frame or a transform as it is on the mirror.
static mat4 flip_conj(mat4 m) {
    for (int c = 0; c < 4; c++)
        for (int r = 0; r < 4; r++)
            if ((c == 0) != (r == 0)) m.m[c * 4 + r] = -m.m[c * 4 + r];
    return m;
}

// Axes of a location (0), rotation (1, Euler) or scale (2) channel that change sign on the mirror.
static bool channel_kind_flips(int kind, int axis) { return kind == 0 ? axis == 0 : kind == 1 ? axis != 0 : false; }

void bbone_curve_mirror(BBoneCurve* c) {
    c->curve_in_x = -c->curve_in_x;
    c->curve_out_x = -c->curve_out_x;
    c->roll_in = -c->roll_in;
    c->roll_out = -c->roll_out;
}

bool bbone_prop_flips(const char* prop) {
    int i = bbone_prop_index(prop);
    return i == 0 || i == 2 || i == 4 || i == 5; // curve in / out X, roll in / out
}

void bone_constraint_mirror(const Armature* a, BoneConstraint* c) {
    mirror_target(a, c->target, sizeof c->target);
    mirror_target(a, c->pole, sizeof c->pole);
    switch (c->type) {
    case CON_LIMIT_LOCATION: swap_negate(&c->min[0], &c->max[0]); break; // the channel's x changes sign
    case CON_LIMIT_ROTATION: // Euler y and z of the channel change sign
        swap_negate(&c->min[1], &c->max[1]);
        swap_negate(&c->min[2], &c->max[2]);
        break;
    case CON_IK:
        // The Standard solver (Blender's) measures the pole angle from the root bone's X axis, which the mirror reverses:
        // -180 - angle, as Blender's Symmetrize. The FABRIK turns the chain by (signed angle from the chain to the
        // pole) + pole angle about the chain's axis; the mirror measures the opposite angle, so the angle flips.
        c->pole_angle = wrap_angle(c->ik_solver == IK_SOLVER_STANDARD ? -TL_PI - c->pole_angle : -c->pole_angle);
        break;
    case CON_CHILD_OF: // the inverse is the parent's frame inverted: mirrored like a frame
        c->childof.inverse = flip_conj(c->childof.inverse);
        break;
    case CON_ARMATURE:
    case CON_SPLINE_IK: { // the bones of the list by their mirrored names, weights in place
        int n = con_list_count(c);
        char names[TL_CON_LIST_MAX][TL_BONE_NAME_LEN];
        const char* ptr[TL_CON_LIST_MAX];
        for (int i = 0; i < n && i < TL_CON_LIST_MAX; i++) {
            con_list_get(c, i, names[i]);
            mirror_target(a, names[i], sizeof names[i]);
            ptr[i] = names[i];
        }
        float w[TL_CON_LIST_MAX];
        memcpy(w, c->list.weight, sizeof w);
        if (con_list_set(c, ptr, n < TL_CON_LIST_MAX ? n : TL_CON_LIST_MAX)) memcpy(c->list.weight, w, sizeof w);
        break;
    }
    case CON_TRANSFORMATION: {
        // A flipped source axis runs its range the other way (t -> 1 - t, the range swapped and negated), so the owner
        // ranges it feeds swap; a flipped owner axis negates its range.
        bool fs[3], ts[3];
        for (int k = 0; k < 3; k++) {
            fs[k] = channel_kind_flips(c->xform.from, k);
            ts[k] = channel_kind_flips(c->xform.to, k);
        }
        for (int i = 0; i < 3; i++) {
            int src = c->xform.map[i] < 3 ? c->xform.map[i] : i;
            if (fs[src]) {
                float t = c->xform.to_min[i];
                c->xform.to_min[i] = c->xform.to_max[i];
                c->xform.to_max[i] = t;
            }
            if (ts[i]) {
                c->xform.to_min[i] = -c->xform.to_min[i];
                c->xform.to_max[i] = -c->xform.to_max[i];
            }
        }
        for (int k = 0; k < 3; k++)
            if (fs[k]) swap_negate(&c->xform.from_min[k], &c->xform.from_max[k]);
        break;
    }
    case CON_ACTION: { // a flipped channel: its range swapped and negated, the frames swapped (the same pose plays)
        int ch = c->act.channel;
        if (ch < CONCH_COUNT && channel_kind_flips(ch / 3, ch % 3)) {
            swap_negate(&c->act.min, &c->act.max);
            float t = c->act.frame_start;
            c->act.frame_start = c->act.frame_end;
            c->act.frame_end = t;
        }
        break;
    }
    default: break;
    }
}

int armature_symmetrize(Armature* a, int direction) { return armature_symmetrize_ex(NULL, a, direction); }

int armature_symmetrize_ex(const Scene* s, Armature* a, int direction) {
    int n = a->bone_count;
    if (n == 0) return 0;
    int* dst_of = malloc(sizeof *dst_of * (size_t)n);
    bool* src = calloc((size_t)n, 1);
    if (!dst_of || !src) {
        free(dst_of);
        free(src);
        return 0;
    }
    for (int b = 0; b < n; b++) dst_of[b] = -1;
    // Sources: selected bones with a side; of a selected pair, the one on the chosen side.
    for (int b = 0; b < n; b++) {
        const Bone* bone = &a->bones[b];
        if (!bone->select || !armature_bone_visible(a, b)) continue;
        char mname[TL_BONE_NAME_LEN];
        bone_mirror_name(bone->name, mname, sizeof mname);
        if (strcmp(mname, bone->name) == 0) continue; // central: nothing to mirror
        int m = armature_find_bone(a, mname);
        if (m < 0 || !a->bones[m].select) {
            src[b] = true;
            continue;
        }
        if (m < b) continue; // the pair was decided from the other bone
        float delta = a->bones[m].head.x - bone->head.x;
        if (delta == 0.0f) delta = a->bones[m].tail.x - bone->tail.x;
        if (delta == 0.0f) continue; // both overlap exactly: no direction (Blender skips them)
        // Blender: the source is the bone on the side `direction` points away from.
        if ((delta < 0.0f ? -1 : 1) == direction) src[m] = true;
        else src[b] = true;
    }
    // Missing mirrors are created (named as the flip), existing ones reused.
    int count = 0;
    for (int b = 0; b < n; b++) {
        if (!src[b]) continue;
        char mname[TL_BONE_NAME_LEN];
        bone_mirror_name(a->bones[b].name, mname, sizeof mname);
        int m = armature_find_bone(a, mname);
        if (m < 0) {
            m = armature_add_bone(a, mname, flip_x(a->bones[b].head), flip_x(a->bones[b].tail));
            if (m < 0) break;
        }
        dst_of[b] = m;
        count++;
    }
    for (int b = 0; b < n; b++) {
        int m = dst_of[b];
        if (m < 0) continue;
        Bone old = a->bones[m];
        bool fresh = m >= n;
        Bone* d = &a->bones[m];
        *d = a->bones[b];
        memcpy(d->name, old.name, sizeof d->name);
        d->head = flip_x(a->bones[b].head);
        d->tail = flip_x(a->bones[b].tail);
        d->roll = -a->bones[b].roll;
        if (!fresh) { // an existing bone keeps its pose
            d->loc = old.loc;
            memcpy(d->quat, old.quat, sizeof d->quat);
            d->scale = old.scale;
        } else {
            d->loc = v3(0, 0, 0);
            quat_identity(d->quat);
            d->scale = v3(1, 1, 1);
        }
        d->select = d->select_head = d->select_tail = true;
        d->rest = old.rest;
        d->pose = old.pose;
        // B-Bones: the shape mirrored (X curves and rolls flip), handles to their mirrors; the pose and the runtime
        // layout of the block stay the target's own.
        d->bbone_pose = old.bbone_pose;
        bbone_curve_mirror(&d->bbone_rest);
        for (int h = 0; h < 2; h++)
            if (d->bbone_handle[h][0]) bone_mirror_name(a->bones[b].bbone_handle[h], d->bbone_handle[h], TL_BONE_NAME_LEN);
        d->bbone_offset = old.bbone_offset;
        d->bbone_prev = old.bbone_prev;
        d->bbone_next = old.bbone_next;
        d->bbone_next_auto = old.bbone_next_auto;
        d->bbone_handle_index[0] = old.bbone_handle_index[0];
        d->bbone_handle_index[1] = old.bbone_handle_index[1];
        d->bbone_rest_key = old.bbone_rest_key;
        // Custom shape: drawn at the mirror of its transform bone, with the mirrored object when there is one (Blender's
        // updateDuplicateCustomBoneShapes)
        if (d->shape_xform[0]) bone_mirror_name(a->bones[b].shape_xform, d->shape_xform, TL_BONE_NAME_LEN);
        if (s) bone_shape_mirror_object(s, d->shape_object, sizeof d->shape_object);
    }
    // Parents: the parent's mirror (just made or already there), else the same central parent.
    for (int b = 0; b < n; b++) {
        int m = dst_of[b];
        if (m < 0) continue;
        Bone* d = &a->bones[m];
        int p = a->bones[b].parent, mp = -1;
        if (p >= 0) {
            mp = dst_of[p] >= 0 ? dst_of[p] : armature_mirror_bone(a, p);
            if (mp < 0 || mp == m) {
                mp = p;
                if (fabsf(d->head.x) > MIRROR_EPS) d->connected = false; // off the axis: not on the central tail
            }
            if (armature_bone_is_ancestor(a, m, mp)) mp = -1;
        }
        d->parent = mp;
        d->connected = d->connected && mp >= 0;
        if (d->connected) a->bones[mp].tail = d->head;
        for (int c = 0; c < d->con_count; c++) bone_constraint_mirror(a, &d->cons[c]);
        // IK limits about Y and Z change sign (the X axis of the mirrored bone is reversed)
        for (int k = 1; k < 3; k++) swap_negate(&d->ik_min[k], &d->ik_max[k]);
    }
    free(dst_of);
    free(src);
    if (count) a->revision++;
    armature_update(a);
    return count;
}

// ---------------------------------------------------------------------------
// Names
// ---------------------------------------------------------------------------

bool bone_autoside_name(const char* name, float head_x, float tail_x, char* out, int cap) {
    snprintf(out, (size_t)cap, "%s", name);
    const char* ext = NULL;
    if (fabsf(head_x) < 1e-6f) {
        if (tail_x < -1e-6f) ext = "R";
        else if (tail_x > 1e-6f) ext = "L";
    } else {
        ext = head_x < 0.0f ? "R" : "L";
    }
    if (!ext || !name[0]) return false;
    char base[TL_BONE_NAME_LEN];
    snprintf(base, sizeof base, "%s", name);
    size_t len = strlen(base);
    for (bool changed = true; changed;) { // old extensions go (Blender: .L .R .Fr .Bk .Top .Bot)
        changed = false;
        if (len > 2 && base[len - 2] == '.' && (base[len - 1] == 'L' || base[len - 1] == 'R')) {
            len -= 2;
            changed = true;
        } else if (len > 3 && base[len - 3] == '.' && (strcmp(base + len - 2, "Fr") == 0 || strcmp(base + len - 2, "Bk") == 0)) {
            len -= 3;
            changed = true;
        } else if (len > 4 && base[len - 4] == '.' && (strcmp(base + len - 3, "Top") == 0 || strcmp(base + len - 3, "Bot") == 0)) {
            len -= 4;
            changed = true;
        }
        base[len] = '\0';
    }
    snprintf(out, (size_t)cap, "%.*s.%s", TL_BONE_NAME_LEN - 3, base, ext);
    return true;
}

void scene_bone_rename(Scene* s, Armature* a, int bone, const char* name) {
    if (!a || bone < 0 || bone >= a->bone_count || !name[0] || strcmp(a->bones[bone].name, name) == 0) return;
    char old[TL_BONE_NAME_LEN];
    snprintf(old, sizeof old, "%s", a->bones[bone].name);
    armature_rename_bone(a, bone, name); // made unique; constraints follow
    const char* now = a->bones[bone].name;
    for (int i = 0; i < s->object_count; i++) // the channel sets that name the bone (channel_set.h)
        if (anim_object_armature(s, i) == a) channel_sets_rename_bone(s, s->objects[i].name, old, now);
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        bool deformed_by = o->type == OBJ_MESH && o->mesh >= 0 && o->deform_armature >= 0 &&
                           o->deform_armature < s->object_count && object_armature(s, &s->objects[o->deform_armature]) == a;
        if (deformed_by) {
            int g = mesh_vgroup_find(&s->meshes[o->mesh], old);
            if (g >= 0) mesh_vgroup_rename(&s->meshes[o->mesh], g, now);
        }
        bool child_of = o->parent >= 0 && o->parent < s->object_count && object_armature(s, &s->objects[o->parent]) == a;
        if ((deformed_by || child_of) && o->mesh >= 0) mesh_pick_rename(&s->meshes[o->mesh], old, now); // faces assigned to it
        if (o->parent >= 0 && o->parent < s->object_count && o->parent_type == PARENT_BONE &&
            object_armature(s, &s->objects[o->parent]) == a && strcmp(o->parent_bone, old) == 0)
            snprintf(o->parent_bone, sizeof o->parent_bone, "%s", now);
        if (o->type == OBJ_ARMATURE && object_armature(s, o) == a) rig_bone_renamed(s, i, old, now); // props, drivers
        if (o->type == OBJ_ARMATURE && object_armature(s, o) == a) nla_bone_renamed(s, i, old, now); // matched bones
    }
    // Curves of the actions this armature's objects play (each action once).
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_ARMATURE || object_armature(s, o) != a) continue;
        for (int l = 0; l < TL_MAX_ANIM_LAYERS; l++) {
            int ai = o->layer_action[l];
            if (ai < 0 || ai >= s->action_cap || !s->actions[ai].used) continue;
            bool seen = false;
            for (int j = 0; j < i && !seen; j++)
                for (int k = 0; k < TL_MAX_ANIM_LAYERS && !seen; k++)
                    seen = s->objects[j].layer_action[k] == ai && s->objects[j].type == OBJ_ARMATURE &&
                           object_armature(s, &s->objects[j]) == a;
            for (int k = 0; k < l && !seen; k++) seen = o->layer_action[k] == ai;
            if (!seen) action_rename_bone(&s->actions[ai], old, now);
        }
    }
}

int scene_bones_autoname(Scene* s, Armature* a) {
    int n = 0;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        if (!bone->select || !armature_bone_visible(a, b)) continue;
        char name[TL_BONE_NAME_LEN];
        if (!bone_autoside_name(bone->name, bone->head.x, bone->tail.x, name, sizeof name)) continue;
        if (strcmp(name, bone->name) == 0) continue;
        scene_bone_rename(s, a, b, name);
        n++;
    }
    return n;
}

int scene_bones_flip_names(Scene* s, Armature* a) {
    int n = a->bone_count, count = 0;
    char(*want)[TL_BONE_NAME_LEN] = malloc(sizeof *want * (size_t)(n ? n : 1));
    if (!want) return 0;
    // Two passes, as Blender's ED_armature_bones_flip_names: every bone leaves its name first, so a selected pair
    // swaps without one of them becoming ".001".
    for (int b = 0; b < n; b++) {
        want[b][0] = '\0';
        Bone* bone = &a->bones[b];
        if (!bone->select || !armature_bone_visible(a, b)) continue;
        bone_mirror_name(bone->name, want[b], TL_BONE_NAME_LEN);
        if (strcmp(want[b], bone->name) == 0) {
            want[b][0] = '\0';
            continue;
        }
        char tmp[TL_BONE_NAME_LEN];
        snprintf(tmp, sizeof tmp, "\x01flip%d", b);
        scene_bone_rename(s, a, b, tmp);
    }
    for (int b = 0; b < n; b++)
        if (want[b][0]) {
            scene_bone_rename(s, a, b, want[b]);
            count++;
        }
    free(want);
    return count;
}

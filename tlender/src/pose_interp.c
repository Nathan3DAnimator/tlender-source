// Correctives by pose (pose_interp.h; plan item I22).
#include "pose_interp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "rig.h"
#include "scene.h"

// --- Data --------------------------------------------------------------------------------------------------------

void pose_interp_free_runtime(PoseInterp* pi) {
    free(pi->solve);
    pi->solve = NULL;
    pi->solve_key = 0;
    pi->solve_n = 0;
}

void pose_interps_free(PoseInterp* list, int count) {
    for (int i = 0; list && i < count; i++) {
        pose_interp_free_runtime(&list[i]);
        free(list[i].poses);
    }
    free(list);
}

bool pose_interps_copy(PoseInterp** dst, int* dst_count, const PoseInterp* src, int count) {
    *dst = NULL, *dst_count = 0;
    if (!count) return true;
    PoseInterp* d = calloc((size_t)count, sizeof *d);
    if (!d) return false;
    for (int i = 0; i < count; i++) {
        d[i] = src[i];
        d[i].solve = NULL, d[i].solve_key = 0, d[i].solve_n = 0;
        d[i].poses = NULL, d[i].pose_cap = 0;
        if (src[i].pose_count) {
            d[i].poses = malloc(sizeof *d[i].poses * (size_t)src[i].pose_count);
            if (!d[i].poses) {
                pose_interps_free(d, i);
                return false;
            }
            memcpy(d[i].poses, src[i].poses, sizeof *d[i].poses * (size_t)src[i].pose_count);
            d[i].pose_cap = src[i].pose_count;
        }
    }
    *dst = d, *dst_count = count;
    return true;
}

int pose_interp_add(Scene* s, int object, const char* name) {
    RigData* r = &s->rig;
    if (object < 0 || object >= s->object_count || s->objects[object].type != OBJ_MESH) return -1;
    if (r->interp_count == r->interp_cap) {
        int cap = r->interp_cap ? r->interp_cap * 2 : 4;
        PoseInterp* p = realloc(r->interps, sizeof *p * (size_t)cap);
        if (!p) return -1;
        r->interps = p, r->interp_cap = cap;
    }
    PoseInterp* pi = &r->interps[r->interp_count];
    memset(pi, 0, sizeof *pi);
    pi->object = object;
    snprintf(pi->name, sizeof pi->name, "%s", name && name[0] ? name : "PoseInterpolator");
    pi->radius = 0.8f;
    pi->enabled = true;
    rig_touch(s);
    return r->interp_count++;
}

void pose_interp_remove(Scene* s, int index) {
    RigData* r = &s->rig;
    if (index < 0 || index >= r->interp_count) return;
    pose_interp_free_runtime(&r->interps[index]);
    free(r->interps[index].poses);
    memmove(r->interps + index, r->interps + index + 1, sizeof *r->interps * (size_t)(r->interp_count - index - 1));
    r->interp_count--;
    rig_touch(s);
}

int pose_interps_of(const Scene* s, int object, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->rig.interp_count; i++)
        if (s->rig.interps[i].object == object) {
            if (out && n < cap) out[n] = i;
            n++;
        }
    return n;
}

static PoseInterp* interp_at(Scene* s, int index) { return index >= 0 && index < s->rig.interp_count ? &s->rig.interps[index] : NULL; }

static const Armature* interp_armature(const Scene* s, const PoseInterp* pi) {
    if (pi->object < 0 || pi->object >= s->object_count) return NULL;
    int ai = object_deform_armature(s, &s->objects[pi->object]);
    return ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
}

bool pose_interp_read(const Scene* s, const PoseInterp* pi, float (*q)[4]) {
    const Armature* a = interp_armature(s, pi);
    if (!a) return false;
    for (int k = 0; k < pi->bone_count; k++) {
        int b = armature_find_bone(a, pi->bones[k]);
        if (b < 0) return false;
        // the bone's rotation in its own channel space, from the evaluated pose (so IK and constraints count)
        mat4 local = armature_pose_to_local(a, b, a->bones[b].pose);
        mat4 rot;
        vec3 loc, scale;
        mat4_decompose(local, &loc, &rot, &scale);
        quat_from_mat4(rot, q[k]);
        quat_normalize(q[k]);
    }
    return true;
}

bool pose_interp_add_bone(Scene* s, int index, const char* bone) {
    PoseInterp* pi = interp_at(s, index);
    if (!pi || !bone || !bone[0] || pi->bone_count >= TL_POSE_INTERP_DRIVERS) return false;
    for (int k = 0; k < pi->bone_count; k++)
        if (strcmp(pi->bones[k], bone) == 0) return false;
    snprintf(pi->bones[pi->bone_count], sizeof pi->bones[0], "%s", bone);
    // the poses stored so far did not move this bone: it is at rest in them
    for (int p = 0; p < pi->pose_count; p++) {
        float* q = pi->poses[p].q[pi->bone_count];
        q[0] = 1.0f, q[1] = q[2] = q[3] = 0.0f;
    }
    pi->bone_count++;
    pose_interp_free_runtime(pi);
    rig_touch(s);
    return true;
}

void pose_interp_remove_bone(Scene* s, int index, int bone) {
    PoseInterp* pi = interp_at(s, index);
    if (!pi || bone < 0 || bone >= pi->bone_count) return;
    for (int k = bone; k + 1 < pi->bone_count; k++) {
        memcpy(pi->bones[k], pi->bones[k + 1], sizeof pi->bones[0]);
        for (int p = 0; p < pi->pose_count; p++) memcpy(pi->poses[p].q[k], pi->poses[p].q[k + 1], sizeof pi->poses[p].q[0]);
    }
    pi->bone_count--;
    pose_interp_free_runtime(pi);
    rig_touch(s);
}

int pose_interp_add_pose(Scene* s, int index, const char* name, const char* key) {
    PoseInterp* pi = interp_at(s, index);
    if (!pi || pi->pose_count >= TL_POSE_INTERP_POSES) return -1;
    float q[TL_POSE_INTERP_DRIVERS][4];
    if (!pose_interp_read(s, pi, q)) return -1;
    if (pi->pose_count == pi->pose_cap) {
        int cap = pi->pose_cap ? pi->pose_cap * 2 : 4;
        PoseInterpPose* p = realloc(pi->poses, sizeof *p * (size_t)cap);
        if (!p) return -1;
        pi->poses = p, pi->pose_cap = cap;
    }
    PoseInterpPose* p = &pi->poses[pi->pose_count];
    memset(p, 0, sizeof *p);
    snprintf(p->key, sizeof p->key, "%s", key ? key : "");
    snprintf(p->name, sizeof p->name, "%s", name && name[0] ? name : p->key[0] ? p->key : "Neutra");
    memcpy(p->q, q, sizeof q);
    p->enabled = true;
    pose_interp_free_runtime(pi);
    rig_touch(s);
    return pi->pose_count++;
}

int pose_interp_add_neutral(Scene* s, int index) {
    PoseInterp* pi = interp_at(s, index);
    if (!pi || pi->pose_count >= TL_POSE_INTERP_POSES) return -1;
    if (pi->pose_count == pi->pose_cap) {
        int cap = pi->pose_cap ? pi->pose_cap * 2 : 4;
        PoseInterpPose* p = realloc(pi->poses, sizeof *p * (size_t)cap);
        if (!p) return -1;
        pi->poses = p, pi->pose_cap = cap;
    }
    PoseInterpPose* p = &pi->poses[pi->pose_count];
    memset(p, 0, sizeof *p);
    snprintf(p->name, sizeof p->name, "Neutra");
    for (int k = 0; k < TL_POSE_INTERP_DRIVERS; k++) p->q[k][0] = 1.0f;
    p->enabled = true;
    pose_interp_free_runtime(pi);
    rig_touch(s);
    return pi->pose_count++;
}

void pose_interp_remove_pose(Scene* s, int index, int pose) {
    PoseInterp* pi = interp_at(s, index);
    if (!pi || pose < 0 || pose >= pi->pose_count) return;
    memmove(pi->poses + pose, pi->poses + pose + 1, sizeof *pi->poses * (size_t)(pi->pose_count - pose - 1));
    pi->pose_count--;
    pose_interp_free_runtime(pi);
    rig_touch(s);
}

bool pose_interp_update_pose(Scene* s, int index, int pose) {
    PoseInterp* pi = interp_at(s, index);
    if (!pi || pose < 0 || pose >= pi->pose_count) return false;
    float q[TL_POSE_INTERP_DRIVERS][4];
    if (!pose_interp_read(s, pi, q)) return false;
    memcpy(pi->poses[pose].q, q, sizeof q);
    pose_interp_free_runtime(pi);
    rig_touch(s);
    return true;
}

// --- The interpolation -------------------------------------------------------------------------------------------

// Rotation distance between two sets of quaternions: the root of the sum of the squared angles, radians
static float pose_dist(const float (*a)[4], const float (*b)[4], int n) {
    float d2 = 0.0f;
    for (int k = 0; k < n; k++) {
        float dot = fabsf(a[k][0] * b[k][0] + a[k][1] * b[k][1] + a[k][2] * b[k][2] + a[k][3] * b[k][3]);
        float ang = 2.0f * acosf(dot > 1.0f ? 1.0f : dot);
        d2 += ang * ang;
    }
    return sqrtf(d2);
}

static float kernel(float d, float radius) {
    float x = d / (radius > 1e-4f ? radius : 1e-4f);
    return expf(-x * x);
}

static uint64_t solve_key(const PoseInterp* pi) {
    uint64_t h = 1469598103934665603ull;
    const uint8_t* p;
#define MIX(ptr, n)                                              \
    for (p = (const uint8_t*)(ptr); p < (const uint8_t*)(ptr) + (n); p++) h = (h ^ *p) * 1099511628211ull
    MIX(&pi->bone_count, sizeof pi->bone_count);
    MIX(&pi->radius, sizeof pi->radius);
    for (int i = 0; i < pi->pose_count; i++) {
        MIX(pi->poses[i].q, sizeof(float) * 4 * (size_t)pi->bone_count);
        MIX(&pi->poses[i].enabled, sizeof pi->poses[i].enabled);
    }
#undef MIX
    return h ? h : 1;
}

// The inverse of the poses' kernel matrix (Gauss-Jordan with pivoting; a small ridge keeps poses that are almost the
// same from blowing it up). Disabled poses are left out (their row and column are the identity's).
static bool solve(PoseInterp* pi) {
    int n = pi->pose_count;
    uint64_t key = solve_key(pi);
    if (pi->solve && pi->solve_key == key && pi->solve_n == n) return true;
    pose_interp_free_runtime(pi);
    if (n <= 0) return false;
    double* a = malloc(sizeof *a * (size_t)n * (size_t)n * 2);
    float* out = malloc(sizeof *out * (size_t)n * (size_t)n);
    if (!a || !out) {
        free(a), free(out);
        return false;
    }
    int w = n * 2;
    for (int i = 0; i < n; i++)
        for (int j = 0; j < n; j++) {
            bool on = pi->poses[i].enabled && pi->poses[j].enabled;
            double v = i == j ? 1.0 + 1e-6 : on ? (double)kernel(pose_dist(pi->poses[i].q, pi->poses[j].q, pi->bone_count), pi->radius) : 0.0;
            a[i * w + j] = v;
            a[i * w + n + j] = i == j ? 1.0 : 0.0;
        }
    bool ok = true;
    for (int c = 0; c < n && ok; c++) {
        int piv = c;
        for (int r = c + 1; r < n; r++)
            if (fabs(a[r * w + c]) > fabs(a[piv * w + c])) piv = r;
        if (fabs(a[piv * w + c]) < 1e-12) {
            ok = false;
            break;
        }
        if (piv != c)
            for (int k = 0; k < w; k++) {
                double t = a[c * w + k];
                a[c * w + k] = a[piv * w + k];
                a[piv * w + k] = t;
            }
        double inv = 1.0 / a[c * w + c];
        for (int k = 0; k < w; k++) a[c * w + k] *= inv;
        for (int r = 0; r < n; r++) {
            if (r == c) continue;
            double f = a[r * w + c];
            if (f == 0.0) continue;
            for (int k = 0; k < w; k++) a[r * w + k] -= f * a[c * w + k];
        }
    }
    if (ok)
        for (int i = 0; i < n; i++)
            for (int j = 0; j < n; j++) out[i * n + j] = (float)a[i * w + n + j];
    free(a);
    if (!ok) {
        free(out);
        return false;
    }
    pi->solve = out, pi->solve_key = key, pi->solve_n = n;
    return true;
}

bool pose_interp_weights(PoseInterp* pi, const float (*q)[4], float* out) {
    int n = pi->pose_count;
    if (n <= 0 || pi->bone_count <= 0 || !solve(pi)) return false;
    float phi[TL_POSE_INTERP_POSES];
    for (int j = 0; j < n; j++) phi[j] = pi->poses[j].enabled ? kernel(pose_dist(q, pi->poses[j].q, pi->bone_count), pi->radius) : 0.0f;
    for (int i = 0; i < n; i++) {
        float v = 0.0f;
        // weight of pose i: the i-th coefficient of the solution of (kernel matrix) x = phi, symmetric
        for (int j = 0; j < n; j++) v += pi->solve[i * n + j] * phi[j];
        out[i] = !pi->poses[i].enabled ? 0.0f : v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    }
    return true;
}

void pose_interp_evaluate(Scene* s) {
    RigData* r = &s->rig;
    for (int i = 0; i < r->interp_count; i++) {
        PoseInterp* pi = &r->interps[i];
        if (!pi->enabled || pi->object < 0 || pi->object >= s->object_count) continue;
        Object* o = &s->objects[pi->object];
        if (o->type != OBJ_MESH || o->mesh < 0) continue;
        Mesh* m = &s->meshes[o->mesh];
        if (!m->sk || m->sk->count < 2) continue;
        float q[TL_POSE_INTERP_DRIVERS][4], w[TL_POSE_INTERP_POSES];
        if (!pose_interp_read(s, pi, q) || !pose_interp_weights(pi, (const float (*)[4])q, w)) continue;
        for (int p = 0; p < pi->pose_count; p++) {
            pi->poses[p].weight = w[p];
            if (!pi->poses[p].key[0]) continue;
            int k = shapekey_find(m, pi->poses[p].key);
            if (k <= 0) continue;
            const ShapeKey* key = &m->sk->keys[k];
            float v = w[p] < key->slider_min ? key->slider_min : w[p] > key->slider_max ? key->slider_max : w[p];
            if (fabsf(key->value - v) > 1e-7f) shapekey_set_value(m, k, v);
        }
    }
}

// --- Corrective made in the pose -----------------------------------------------------------------------------------

// out = the object's deformation of the positions `in` (the Armature modifier as scene_evaluate applies it)
static void deform_points(const Scene* s, const Object* o, const Armature* a, mat4 rel, Mesh* m, const vec3* in, vec3* out) {
    int dq_group = o->deform_preserve_volume && o->deform_dq_blend[0] ? mesh_vgroup_find(m, o->deform_dq_blend) : -1;
    if (dq_group >= 0) armature_deform_from_dq(a, rel, m, in, out, m->vgroups[dq_group].w);
    else armature_deform_from_ex(a, rel, m, in, out, o->deform_preserve_volume);
}

static bool mat3_inverse(const float m[9], float out[9]) {
    float a = m[0], b = m[1], c = m[2], d = m[3], e = m[4], f = m[5], g = m[6], h = m[7], i = m[8];
    float det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (fabsf(det) < 1e-20f) return false;
    float k = 1.0f / det;
    out[0] = (e * i - f * h) * k, out[1] = (c * h - b * i) * k, out[2] = (b * f - c * e) * k;
    out[3] = (f * g - d * i) * k, out[4] = (a * i - c * g) * k, out[5] = (c * d - a * f) * k;
    out[6] = (d * h - e * g) * k, out[7] = (b * g - a * h) * k, out[8] = (a * e - b * d) * k;
    return true;
}

int corrective_from_posed(Scene* s, int object, const vec3* target, const char* name, float* max_err) {
    if (max_err) *max_err = 0.0f;
    if (object < 0 || object >= s->object_count) return -1;
    Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->in_edit) return -1;
    Mesh* m = &s->meshes[o->mesh];
    if (!m->vert_count || (m->sk && m->sk->edit_key >= 0)) return -1;
    int ai = object_deform_armature(s, o);
    const Armature* a = ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
    mat4 inv, rel = mat4_identity();
    bool skinned = a && a->bone_count && m->vgroup_count && mat4_inverse(object_matrix(o), &inv);
    if (skinned) rel = mat4_mul(inv, object_matrix(&s->objects[ai]));
    // the key (new or rewritten), out of the mix while the rest is measured
    if (!m->sk || m->sk->count == 0) {
        if (shapekey_add(m, "Basis", false) < 0) return -1;
    }
    int k = name && name[0] ? shapekey_find(m, name) : -1;
    int keep_active = m->sk->active;
    if (k <= 0) {
        k = shapekey_add(m, name && name[0] ? name : "Corretiva", false);
        if (k < 0) return -1;
    }
    m->sk->active = keep_active >= 0 && keep_active < m->sk->count ? keep_active : k;
    shapekey_set_value(m, k, 0.0f);
    uint32_t nv = m->vert_count;
    vec3* base = malloc(sizeof *base * nv);  // the shape before the armature, without this key
    vec3* x = malloc(sizeof *x * nv);        // base + the key's offsets so far
    vec3* dx = malloc(sizeof *dx * nv);      // the deformation of x
    vec3* probe = malloc(sizeof *probe * nv);
    vec3* dp = malloc(sizeof *dp * nv);
    float (*jac)[9] = malloc(sizeof *jac * nv);
    vec3* off = calloc(nv, sizeof *off);
    if (!base || !x || !dx || !probe || !dp || !jac || !off) {
        free(base), free(x), free(dx), free(probe), free(dp), free(jac), free(off);
        return -1;
    }
    if (shapekeys_active(m)) shapekeys_evaluate(m, base);
    else memcpy(base, m->co, sizeof *base * nv);
    float worst = 0.0f;
    if (!skinned) {
        for (uint32_t v = 0; v < nv; v++) off[v] = v3_sub(target[v], base[v]);
    } else {
        // The deformation of a vertex is (close to) a linear map of where it starts: its matrix comes from moving
        // the start along each axis. Linear blend skinning is exactly that, so one step lands on the target; dual
        // quaternions and B-Bones are not, and a few more steps close what is left.
        float h = 0.0f;
        for (uint32_t v = 0; v < nv; v++) h = fmaxf(h, fmaxf(fabsf(base[v].x), fmaxf(fabsf(base[v].y), fabsf(base[v].z))));
        h = h > 0.0f ? h * 1e-3f : 1e-3f;
        for (int iter = 0; iter < 6; iter++) {
            for (uint32_t v = 0; v < nv; v++) x[v] = v3_add(base[v], off[v]);
            deform_points(s, o, a, rel, m, x, dx);
            worst = 0.0f;
            for (uint32_t v = 0; v < nv; v++) worst = fmaxf(worst, v3_len(v3_sub(target[v], dx[v])));
            if (worst < 1e-6f) break;
            for (int ax = 0; ax < 3; ax++) {
                for (uint32_t v = 0; v < nv; v++) {
                    probe[v] = x[v];
                    if (ax == 0) probe[v].x += h;
                    else if (ax == 1) probe[v].y += h;
                    else probe[v].z += h;
                }
                deform_points(s, o, a, rel, m, probe, dp);
                for (uint32_t v = 0; v < nv; v++) {
                    vec3 col = v3_scale(v3_sub(dp[v], dx[v]), 1.0f / h);
                    jac[v][0 + ax] = col.x, jac[v][3 + ax] = col.y, jac[v][6 + ax] = col.z;
                }
            }
            for (uint32_t v = 0; v < nv; v++) {
                vec3 e = v3_sub(target[v], dx[v]);
                float ji[9];
                if (!mat3_inverse(jac[v], ji)) continue; // a vertex the pose collapsed: left where it is
                off[v].x += ji[0] * e.x + ji[1] * e.y + ji[2] * e.z;
                off[v].y += ji[3] * e.x + ji[4] * e.y + ji[5] * e.z;
                off[v].z += ji[6] * e.x + ji[7] * e.y + ji[8] * e.z;
            }
        }
        for (uint32_t v = 0; v < nv; v++) x[v] = v3_add(base[v], off[v]);
        deform_points(s, o, a, rel, m, x, dx);
        worst = 0.0f;
        for (uint32_t v = 0; v < nv; v++) worst = fmaxf(worst, v3_len(v3_sub(target[v], dx[v])));
    }
    // offsets too small to matter are not kept (the key stays sparse: only where the sculpt changed the pose)
    float tiny = 0.0f;
    for (uint32_t v = 0; v < nv; v++) tiny = fmaxf(tiny, v3_len(off[v]));
    tiny *= 1e-5f;
    for (uint32_t v = 0; v < nv; v++)
        if (v3_len(off[v]) <= tiny) off[v] = v3(0, 0, 0);
    shapekey_set_offsets(m, k, off);
    shapekey_set_value(m, k, 1.0f);
    shapekeys_touch(m);
    if (max_err) *max_err = worst;
    free(base), free(x), free(dx), free(probe), free(dp), free(jac), free(off);
    return k;
}

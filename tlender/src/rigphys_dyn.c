// Dynamics of bone chains (rigphys.h): the tails of the simulated bones in world space, with substeps, stiffness toward
// the animated pose, cone limits, capsule collisions against bones and meshes. Serial and in a fixed order, so playing,
// restoring the cache and catching up give the same poses bit for bit. A jiggle bone (BSIM_JIGGLE) also has its head on
// a damped spring around the animated head. The output blends the simulated bones with the animated ones by the
// influence (bone x armature), on top of the cached states: changing it never resimulates.
#include <float.h>
#include <math.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "platform.h"
#include "rig.h"
#include "rigphys_internal.h"
#include "sim.h"

// tail x, previous tail xp, head h (world, where the tail hangs from), the jiggle's head hs and its velocity hv, the
// driven head of the last substep hd (the spring's inertia), and the X axis the bone showed last (world; zero: none yet),
// the twist a chain link folded far from its pose keeps (#179)
#define DYN_BONE_FLOATS 21
#define DYN_ROOT_FLOATS 10 // a root's world matrix: position, quaternion, scale

uint64_t rp_hash(uint64_t h, const void* p, size_t n) {
    const unsigned char* c = p;
    for (size_t i = 0; i < n; i++) h = (h ^ c[i]) * 1099511628211ull;
    return h;
}

// TLENDER_RP_PROFILE=1: the time of the bone and mesh collisions and of the colliders' update, per frame
static bool g_prof_on;
static double g_prof[3];

static uint64_t hash_mat(uint64_t h, mat4 m) { return rp_hash(h, m.m, sizeof m.m); }

void dyn_free(DynRt* d) {
    if (!d) return;
    free(d->order);
    free(d->role);
    free(d->dyn);
    free(d->root);
    free(d->group);
    free(d->obst);
    free(d->obst_start);
    free(d->chain);
    free(d->chain_start);
    free(d->anim);
    free(d->written);
    free(d->has_written);
    free(d->state);
    rpc_free(&d->cache);
    for (int i = 0; i < d->ncol; i++) rpcol_free(&d->col[i]);
    free(d->col);
    phys_world_free(&d->world);
    free(d);
}

static vec3 mat_pos(mat4 m) { return v3(m.m[12], m.m[13], m.m[14]); }

static float bone_len(const Armature* a, int b) {
    const Bone* bo = &a->bones[b];
    return v3_len(v3_sub(bo->tail, bo->head));
}

// Squared distance between segments p1-q1 and p2-q2 (Ericson), with the closest parameters.
static float seg_seg_dist2(vec3 p1, vec3 q1, vec3 p2, vec3 q2, float* s, float* t) {
    vec3 d1 = v3_sub(q1, p1), d2 = v3_sub(q2, p2), r = v3_sub(p1, p2);
    float a = v3_dot(d1, d1), e = v3_dot(d2, d2), f = v3_dot(d2, r);
    if (a <= 1e-12f && e <= 1e-12f) {
        *s = *t = 0;
        return v3_dot(r, r);
    }
    if (a <= 1e-12f) {
        *s = 0;
        *t = clampf(f / e, 0, 1);
    } else {
        float c = v3_dot(d1, r);
        if (e <= 1e-12f) {
            *t = 0;
            *s = clampf(-c / a, 0, 1);
        } else {
            float b = v3_dot(d1, d2), den = a * e - b * b;
            *s = den > 1e-12f ? clampf((b * f - c * e) / den, 0, 1) : 0;
            *t = (b * *s + f) / e;
            if (*t < 0) {
                *t = 0;
                *s = clampf(-c / a, 0, 1);
            } else if (*t > 1) {
                *t = 1;
                *s = clampf((b - c) / a, 0, 1);
            }
        }
    }
    vec3 c1 = v3_add(p1, v3_scale(d1, *s)), c2 = v3_add(p2, v3_scale(d2, *t));
    vec3 dd = v3_sub(c1, c2);
    return v3_dot(dd, dd);
}

static float point_seg_param(vec3 p, vec3 a, vec3 b) {
    vec3 ab = v3_sub(b, a);
    float l2 = v3_dot(ab, ab);
    return l2 > 1e-12f ? clampf(v3_dot(v3_sub(p, a), ab) / l2, 0, 1) : 0;
}

static float world_scale(mat4 w) { return cbrtf(fabsf(mat4_det3(w))) + 1e-12f; }

// --- Setup ---------------------------------------------------------------------------------------------------------------

static bool collider_object(const Scene* s, int arm_obj, int i, bool* own) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || !s->meshes[o->mesh].used || !o->visible) return false;
    const Armature* a = object_armature_c(s, &s->objects[arm_obj]);
    *own = a->dyn.collide_own && object_deform_armature(s, o) == arm_obj && s->meshes[o->mesh].vgroup_count > 0;
    if (*own) return true;
    return a->dyn.collide_others && o->collision.use;
}

static uint64_t setup_key(const Scene* s, const DynRt* d, const Armature* a) {
    uint64_t h = 1469598103934665603ull;
    h = rp_hash(h, &a->bone_count, sizeof a->bone_count);
    h = rp_hash(h, &a->revision, sizeof a->revision);
    h = rp_hash(h, &a->dyn, offsetof(ArmDynamics, influence)); // the layers over it (influence, bake...) left out
    h = rp_hash(h, &s->frame_start, sizeof s->frame_start);
    h = rp_hash(h, &s->fps, sizeof s->fps);
    for (int b = 0; b < a->bone_count; b++) {
        h = rp_hash(h, &a->bones[b].parent, sizeof a->bones[b].parent);
        h = rp_hash(h, &a->bones[b].dyn, offsetof(BoneDynamics, influence)); // the influence only blends the output
    }
    bool want_mesh = false;
    for (int b = 0; b < a->bone_count; b++) want_mesh |= a->bones[b].dyn.enabled && a->bones[b].dyn.collide_mesh;
    h = rp_hash(h, &want_mesh, sizeof want_mesh);
    if (want_mesh)
        for (int i = 0; i < s->object_count; i++) {
            bool own;
            if (i == d->object || !collider_object(s, d->object, i, &own)) continue;
            const Mesh* m = &s->meshes[s->objects[i].mesh];
            h = rp_hash(h, &i, sizeof i);
            h = rp_hash(h, &own, sizeof own);
            h = rp_hash(h, &m->revision, sizeof m->revision);
            h = rp_hash(h, &m->weight_revision, sizeof m->weight_revision);
            h = rp_hash(h, &m->vert_count, sizeof m->vert_count);
        }
    return h;
}

// The collider's world positions now: own meshes skinned with the animated pose (deterministic, whatever the bones
// show), the others as they are evaluated.
static void collider_positions(Scene* s, DynRt* d, Armature* a, RpCollider* c) {
    const Object* o = &s->objects[c->object];
    Mesh* m = &s->meshes[o->mesh];
    mat4 wm = object_matrix(o);
    if (c->own) {
        mat4 inv;
        if (!mat4_inverse(wm, &inv)) inv = mat4_identity();
        mat4 rel = mat4_mul(inv, object_matrix(&s->objects[d->object]));
        // the animated pose in the bones for the matrices, then back
        mat4* keep = malloc(sizeof *keep * (size_t)a->bone_count);
        if (!keep) return;
        for (int b = 0; b < a->bone_count; b++) {
            keep[b] = a->bones[b].pose;
            a->bones[b].pose = d->anim[b];
        }
        const DeformLayout* l = armature_deform_layout(a, rel, m);
        if (l) {
            uint64_t key = l->key ^ ((uint64_t)m->weight_revision << 32) ^ m->revision;
            if (key != c->skin_key || c->skin.vert_count != m->vert_count) {
                skin_tables_build(m, l, 0, &c->skin);
                c->skin_key = key;
            }
            float(*mats)[12] = malloc(sizeof *mats * (l->mat_count ? l->mat_count : 1));
            if (mats) {
                armature_deform_matrices(a, rel, l, mats);
                skin_tables_deform(&c->skin, m->co, (const float(*)[12])mats, c->p1);
                free(mats);
            }
        } else {
            memcpy(c->p1, m->co, sizeof *c->p1 * c->nv);
        }
        for (int b = 0; b < a->bone_count; b++) a->bones[b].pose = keep[b];
        free(keep);
    } else {
        const Mesh* em = object_eval_mesh(s, o);
        if (!em || em->vert_count != c->nv) em = m;
        memcpy(c->p1, em->co, sizeof *c->p1 * c->nv);
    }
    for (uint32_t v = 0; v < c->nv; v++) c->p1[v] = mat4_mul_point(wm, c->p1[v]);
}

static void build_colliders(Scene* s, DynRt* d, Armature* a) {
    for (int i = 0; i < d->ncol; i++) rpcol_free(&d->col[i]);
    free(d->col);
    d->col = NULL;
    d->ncol = 0;
    uint64_t need = 0; // groups of the bones that collide with meshes
    for (int b = 0; b < d->nb; b++)
        if (d->role[b] == 2 && a->bones[b].dyn.collide_mesh) need |= 1ull << d->group[b];
    if (!need) return;
    for (int i = 0; i < s->object_count; i++) {
        bool own;
        if (i == d->object || !collider_object(s, d->object, i, &own)) continue;
        Mesh* m = &s->meshes[s->objects[i].mesh];
        if (!m->vert_count || !m->tri_count) continue;
        RpCollider* nc = realloc(d->col, sizeof *nc * (size_t)(d->ncol + 1));
        if (!nc) return;
        d->col = nc;
        RpCollider* c = &d->col[d->ncol];
        memset(c, 0, sizeof *c);
        c->object = i;
        c->own = own;
        c->nv = m->vert_count;
        // the vertices' masks: the groups of the written bones whose vertex group weighs this much on them
        uint64_t* vmask = calloc(c->nv, sizeof *vmask);
        c->tri = malloc(sizeof *c->tri * 3 * (size_t)m->tri_count);
        c->mask = malloc(sizeof *c->mask * (size_t)m->tri_count);
        c->p0 = malloc(sizeof *c->p0 * c->nv);
        c->p1 = malloc(sizeof *c->p1 * c->nv);
        if (!vmask || !c->tri || !c->mask || !c->p0 || !c->p1) {
            free(vmask);
            rpcol_free(c);
            continue;
        }
        if (own)
            for (int b = 0; b < d->nb; b++) {
                if (d->role[b] == 0) continue;
                int g = -1;
                for (int k = 0; k < m->vgroup_count && g < 0; k++)
                    if (strcmp(m->vgroups[k].name, a->bones[b].name) == 0) g = k;
                if (g < 0) continue;
                uint64_t bit = 1ull << d->group[b];
                for (uint32_t v = 0; v < c->nv; v++)
                    if (m->vgroups[g].w[v] >= a->dyn.exclude_weight) vmask[v] |= bit;
            }
        for (uint32_t t = 0; t < m->tri_count; t++) {
            uint32_t v0 = m->loops[m->rindices[3 * t]], v1 = m->loops[m->rindices[3 * t + 1]], v2 = m->loops[m->rindices[3 * t + 2]];
            uint64_t mk = vmask[v0] | vmask[v1] | vmask[v2];
            // A part of the mesh the simulated bones move is left out for every chain, not only its own: the collider
            // is skinned with the animated pose, where that part is not (its bones hang where the simulation took
            // them), and the chains meet each other through their capsules (collide_bones). Two wires of a character
            // hit each other's still, animated ghosts and were thrown around every frame (22/11/2026, the user's
            // BonesCollision.tlend: 420 links turning more than 60° in a frame, none without the meshes).
            if (mk) continue;
            c->tri[3 * c->nt] = v0, c->tri[3 * c->nt + 1] = v1, c->tri[3 * c->nt + 2] = v2;
            c->mask[c->nt++] = mk;
        }
        free(vmask);
        if (getenv("TLENDER_RP_DEBUG"))
            printf("  collider %d own %d: %u of %u triangles kept, need %llx\n", i, own, c->nt, m->tri_count, (unsigned long long)need);
        if (!c->nt) {
            rpcol_free(c);
            continue;
        }
        collider_positions(s, d, a, c);
        memcpy(c->p0, c->p1, sizeof *c->p0 * c->nv);
        if (!rpcol_build(c)) {
            rpcol_free(c);
            continue;
        }
        d->ncol++;
    }
}

static void free_setup(DynRt* d) {
    free(d->order), d->order = NULL;
    free(d->role), d->role = NULL;
    free(d->dyn), d->dyn = NULL;
    free(d->root), d->root = NULL;
    free(d->group), d->group = NULL;
    free(d->obst), d->obst = NULL;
    free(d->obst_start), d->obst_start = NULL;
    free(d->chain), d->chain = NULL;
    free(d->chain_start), d->chain_start = NULL;
    free(d->state), d->state = NULL;
    d->norder = d->ndyn = d->nroot = d->nstate = d->ngroups = 0;
}

static bool build_setup(Scene* s, DynRt* d, Armature* a) {
    free_setup(d);
    int nb = a->bone_count;
    if (nb != d->nb) {
        free(d->anim), free(d->written), free(d->has_written);
        d->anim = calloc((size_t)nb + 1, sizeof *d->anim);
        d->written = calloc((size_t)nb + 1, sizeof *d->written);
        d->has_written = calloc((size_t)nb + 1, sizeof *d->has_written);
        if (!d->anim || !d->written || !d->has_written) return false;
        for (int b = 0; b < nb; b++) d->anim[b] = a->bones[b].pose;
        d->nb = nb;
    }
    d->order = malloc(sizeof *d->order * (size_t)(nb + 1));
    d->role = calloc((size_t)nb + 1, sizeof *d->role);
    d->dyn = malloc(sizeof *d->dyn * (size_t)(nb + 1));
    d->root = malloc(sizeof *d->root * (size_t)(nb + 1));
    d->group = calloc((size_t)nb + 1, sizeof *d->group);
    int* depth = malloc(sizeof *depth * (size_t)(nb + 1));
    if (!d->order || !d->role || !d->dyn || !d->root || !d->group || !depth) {
        free(depth);
        return false;
    }
    for (int b = 0; b < nb; b++) {
        int k = 0, p = a->bones[b].parent;
        while (p >= 0 && p < nb && k <= nb) p = a->bones[p].parent, k++;
        depth[b] = k;
        d->role[b] = a->bones[b].dyn.enabled && bone_len(a, b) > 1e-6f ? 2 : 0;
    }
    // bones by depth (stable): parents first
    int n = 0;
    for (int dep = 0; n < nb && dep <= nb; dep++)
        for (int b = 0; b < nb; b++)
            if (depth[b] == dep) d->order[n++] = b;
    free(depth);
    for (int k = 0; k < n; k++) {
        int b = d->order[k], p = a->bones[b].parent;
        if (d->role[b] == 0 && p >= 0 && p < nb && d->role[p] > 0) d->role[b] = 1;
    }
    // keep only the written bones, number the simulated ones and the roots, groups by connected chains
    int m = 0;
    for (int k = 0; k < n; k++)
        if (d->role[d->order[k]]) d->order[m++] = d->order[k];
    d->norder = m;
    int groups = 0;
    for (int b = 0; b < nb; b++) d->dyn[b] = d->root[b] = -1;
    for (int k = 0; k < m; k++) {
        int b = d->order[k], p = a->bones[b].parent;
        bool is_root = p < 0 || p >= nb || d->role[p] == 0;
        if (is_root) {
            d->root[b] = d->nroot++;
            d->group[b] = (uint8_t)(groups++ % 64);
        } else {
            d->group[b] = d->group[p];
        }
        if (d->role[b] == 2) d->dyn[b] = d->ndyn++;
    }
    d->ngroups = groups;
    // the chains: each root's written bones in order (they run in parallel, one task per root)
    d->chain = malloc(sizeof *d->chain * (size_t)(m + 1));
    d->chain_start = calloc((size_t)d->nroot + 2, sizeof *d->chain_start);
    int* rootof = malloc(sizeof *rootof * (size_t)(nb + 1));
    if (!d->chain || !d->chain_start || !rootof) {
        free(rootof);
        return false;
    }
    for (int k = 0; k < m; k++) {
        int b = d->order[k];
        rootof[b] = d->root[b] >= 0 ? d->root[b] : rootof[a->bones[b].parent];
        d->chain_start[rootof[b] + 1]++;
    }
    for (int r = 0; r < d->nroot; r++) d->chain_start[r + 1] += d->chain_start[r];
    {
        int* fill = calloc((size_t)d->nroot + 1, sizeof *fill);
        if (!fill) {
            free(rootof);
            return false;
        }
        for (int k = 0; k < m; k++) {
            int b = d->order[k], r = rootof[b];
            d->chain[d->chain_start[r] + fill[r]++] = b;
        }
        free(fill);
    }
    free(rootof);
    d->nstate = d->ndyn * DYN_BONE_FLOATS + d->nroot * DYN_ROOT_FLOATS;
    d->state = calloc((size_t)d->nstate + 1, sizeof *d->state);
    if (!d->state) return false;
    // obstacles: capsules of simulated bones that collide and collider bones, not the bone itself, its parent or
    // children, nor the ones whose capsules already touch it at rest
    d->obst_start = calloc((size_t)d->ndyn + 1, sizeof *d->obst_start);
    int cap = 64, cnt = 0;
    d->obst = malloc(sizeof *d->obst * (size_t)cap);
    if (!d->obst_start || !d->obst) return false;
    for (int k = 0; k < m; k++) {
        int b = d->order[k];
        if (d->role[b] != 2) continue;
        int di = d->dyn[b];
        d->obst_start[di] = cnt;
        const Bone* bb = &a->bones[b];
        if (!bb->dyn.collide_bones || bb->dyn.radius <= 0) continue;
        for (int o = 0; o < nb; o++) {
            const Bone* ob = &a->bones[o];
            bool capsule = ob->dyn.radius > 0 && ((d->role[o] == 2 && ob->dyn.collide_bones) || (ob->dyn.collider && d->role[o] != 2));
            if (!capsule || o == b || ob->parent == b || bb->parent == o) continue;
            float u, w;
            float dist2 = seg_seg_dist2(bb->head, bb->tail, ob->head, ob->tail, &u, &w);
            float rr = bb->dyn.radius + ob->dyn.radius;
            if (dist2 < rr * rr * 1.01f) continue; // touching at rest: an attachment, not a collision
            if (cnt == cap) {
                cap *= 2;
                int* no = realloc(d->obst, sizeof *no * (size_t)cap);
                if (!no) return false;
                d->obst = no;
            }
            d->obst[cnt++] = o;
        }
    }
    d->obst_start[d->ndyn] = cnt;
    for (int k = d->ndyn - 1; k >= 0; k--) // bones skipped above (no collision) start where the next does
        if (d->obst_start[k] > d->obst_start[k + 1]) d->obst_start[k] = d->obst_start[k + 1];
    build_colliders(s, d, a);
    rpc_init(&d->cache, s->frame_start, d->nstate);
    d->live = INT_MIN;
    return true;
}

bool dyn_setup_valid(const Scene* cs, DynRt* d) {
    Scene* s = (Scene*)cs;
    if (d->object < 0 || d->object >= s->object_count || strcmp(s->objects[d->object].name, d->name) != 0) return false;
    Armature* a = object_armature(s, &s->objects[d->object]);
    if (!a) return false;
    uint64_t key = setup_key(s, d, a);
    if (key == d->setup_key && d->state) return d->ndyn > 0;
    // a new setup: the animated poses first (what the bones show may be the old output)
    if (d->anim && d->nb == a->bone_count)
        for (int b = 0; b < d->nb; b++)
            if (d->has_written[b] && memcmp(a->bones[b].pose.m, d->written[b].m, sizeof(mat4)) == 0) a->bones[b].pose = d->anim[b];
    if (d->has_written && d->nb == a->bone_count) memset(d->has_written, 0, sizeof *d->has_written * (size_t)d->nb);
    d->setup_key = key;
    if (!build_setup(s, d, a)) {
        free_setup(d);
        return false;
    }
    return d->ndyn > 0;
}

void dyn_restore_animated(Scene* s, DynRt* d) {
    if (d->object < 0 || d->object >= s->object_count) return;
    Armature* a = object_armature(s, &s->objects[d->object]);
    if (!a || !d->anim || d->nb != a->bone_count) return;
    bool any = false;
    for (int b = 0; b < d->nb; b++)
        if (d->has_written[b] && memcmp(a->bones[b].pose.m, d->written[b].m, sizeof(mat4)) == 0) {
            a->bones[b].pose = d->anim[b];
            any = true;
        }
    memset(d->has_written, 0, sizeof *d->has_written * (size_t)d->nb);
    rig_pin_clear(a); // the animated poses everywhere (the rig runs again when pins were on)
    if (any && a->bbone_mat_count) armature_bbone_update(a);
}

// --- Matrices ---------------------------------------------------------------------------------------------------------

static void mat_to_trs(mat4 m, float out[10]) {
    vec3 loc, sc;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &sc);
    float q[4];
    quat_from_mat4(rot, q);
    quat_normalize(q);
    out[0] = loc.x, out[1] = loc.y, out[2] = loc.z;
    memcpy(out + 3, q, sizeof q);
    out[7] = sc.x, out[8] = sc.y, out[9] = sc.z;
}

static mat4 trs_lerp(const float a[10], const float b[10], float t) {
    float q[4], qa[4], qb[4];
    memcpy(qa, a + 3, sizeof qa);
    memcpy(qb, b + 3, sizeof qb);
    quat_slerp(qa, qb, t, q);
    quat_normalize(q);
    vec3 p = v3(a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t);
    vec3 sc = v3(a[7] + (b[7] - a[7]) * t, a[8] + (b[8] - a[8]) * t, a[9] + (b[9] - a[9]) * t);
    return mat4_mul(mat4_translate(p), mat4_mul(mat4_from_quat(q), mat4_scale(sc)));
}

// The bone at a pose whose Y axis turns from the driven one to point at x (the smallest rotation: the twist stays).
static mat4 aim_at(mat4 dw, vec3 h, vec3 goal, vec3 x) {
    float q[4];
    quat_between(v3_sub(goal, h), v3_sub(x, h), q);
    mat4 r = mat4_from_quat(q);
    return mat4_mul(mat4_translate(h), mat4_mul(r, mat4_mul(mat4_translate(v3_scale(h, -1)), dw)));
}

// The same with the twist about the bone carried over from the X axis it showed last (ref, world; zero: none yet): the
// shortest rotation from the driven pose loses its twist where the link folds far from it (a heavy chain of links
// pointing up, hanging: two nearly opposite directions, whose cross product any small motion of the tip turned), and the
// link and the chain under it spun about themselves from frame to frame (#179). So the twist is the last one, moved onto
// the plane across the bone; close to its pose (within 120°) it goes back toward the animation's at most 15° a substep.
// The twist then never jumps, folded or not, and a link at its pose shows the animation's twist as always.
static mat4 aim_twist(mat4 dw, vec3 h, vec3 goal, vec3 x, const float* ref) {
    mat4 m = aim_at(dw, h, goal, x);
    vec3 rx = v3(ref[0], ref[1], ref[2]);
    if (v3_dot(rx, rx) < 0.25f) return m; // none yet (the first frame, a reset): the shortest rotation
    vec3 gd = v3_norm(v3_sub(goal, h)), xd = v3_norm(v3_sub(x, h));
    vec3 x0 = v3_norm(v3(m.m[0], m.m[1], m.m[2])); // the animation's twist (shortest rotation)
    vec3 rp = v3_sub(rx, v3_scale(xd, v3_dot(rx, xd)));
    if (v3_len(rp) < 1e-3f) return m;
    rp = v3_norm(rp);
    float c = v3_dot(gd, xd);
    float back = c <= -0.5f ? 0.0f : c >= 0.0f ? 1.0f : (c + 0.5f) / 0.5f; // how much it may go back to the animation
    back = back * back * (3.0f - 2.0f * back);
    if (back > 0.0f) {
        float a = atan2f(v3_dot(v3_cross(rp, x0), xd), v3_dot(rp, x0));
        const float STEP = 0.26179939f; // 15°
        float st = a * 0.35f * back;
        st = st > STEP ? STEP : st < -STEP ? -STEP : st;
        float q[4];
        quat_from_axis_angle(xd, st, q);
        rp = v3_norm(mat4_mul_dir(mat4_from_quat(q), rp));
    }
    float ang = atan2f(v3_dot(v3_cross(x0, rp), xd), v3_dot(x0, rp)); // the whole turn: x0 onto the kept twist
    float q[4];
    quat_from_axis_angle(xd, ang, q);
    mat4 r = mat4_from_quat(q);
    return mat4_mul(mat4_translate(h), mat4_mul(r, mat4_mul(mat4_translate(v3_scale(h, -1)), m)));
}

// --- The frame ----------------------------------------------------------------------------------------------------------

typedef struct FrameCtx {
    Scene* s;
    DynRt* d;
    Armature* a;
    mat4 w, winv;
    float ws;            // the armature object's scale (radii)
    mat4* local;         // per bone: inv(A parent) * A (the animated local of the written bones)
    mat4* sw;            // per bone: the world matrix being simulated
    vec3* sch;           // the capsules at the start of the substep (what the other chains see)
    vec3* sct;
    float* st;
    const float* rp_prev; // the substep being run (the chains in parallel)
    const float* rp_cur;
    float sub_t, sub_dt;
    int sub_step;
    int* cand;           // per simulated bone: the obstacles close enough this frame (a broad phase of d->obst)
    int* cand_start;
    vec3* ch;            // per bone: its capsule now (world head, tail, radius; radius 0: none)
    vec3* ct;
    float* cr;
    vec3 gravity;
    PhysWeights weights;
} FrameCtx;

static mat4 driven(FrameCtx* f, int b, const float* root_prev, const float* root_cur, float t) {
    DynRt* d = f->d;
    if (d->root[b] >= 0) {
        if (!root_prev) return mat4_mul(f->w, d->anim[b]);
        return trs_lerp(root_prev + DYN_ROOT_FLOATS * d->root[b], root_cur + DYN_ROOT_FLOATS * d->root[b], t);
    }
    return mat4_mul(f->sw[f->a->bones[b].parent], f->local[b]);
}

// A bone's world matrix in the frame, and its capsule kept with it (the obstacles read the capsules)
static void set_sw(FrameCtx* f, int b, mat4 m) {
    f->sw[b] = m;
    if (f->cr[b] > 0) {
        f->ch[b] = mat_pos(m);
        f->ct[b] = mat4_mul_point(m, v3(0, bone_len(f->a, b), 0));
    }
}

static vec3 safe_dir(vec3 v, vec3 fallback) {
    float l = v3_len(v);
    return l > 1e-9f ? v3_scale(v, 1.0f / l) : fallback;
}

// The signed distance of p to the collider c (out of it: positive; behind a face within `inner`: negative), and the
// surface point and its normal; false when nothing is that near (or p is deeper: the other side of a thin part).
static bool col_signed(const FrameCtx* f, int c, vec3 p, float reach, float inner, uint64_t bit, float t, vec3* q, vec3* n,
                       float* sd) {
    float dist;
    if (!rpcol_closest(&f->d->col[c], p, reach + inner, bit, t, q, n, &dist)) return false;
    float side = v3_dot(v3_sub(p, *q), *n);
    if (side >= 0) {
        if (dist >= reach) return false;
        *sd = dist;
    } else {
        if (dist >= inner) return false;
        *sd = -dist;
    }
    return true;
}

// The tail x of a simulated bone (head h, length len) out of the meshes at one place: the tail sphere and the capsule's
// middle. Returns whether something pushed it (n: the last push's direction).
// The clearance asked grows along the link from what its head has to the full radius at the tail (22/11/2026, the
// user's BonesCollision.tlend: wires lying on the body, their roots, animated, a little inside the colliders the user
// marked). The head is pinned where its parent (or the animation) put it: asking the capsule's middle to be as far out
// as the tail was impossible with the head inside, and each substep threw the tail from one side to the other.
static bool collide_mesh_at(FrameCtx* f, int b, vec3 h, float len, vec3* x, float t, vec3* push_n) {
    DynRt* d = f->d;
    const Bone* bo = &f->a->bones[b];
    float r = bo->dyn.radius * f->ws, margin = f->a->dyn.margin, rr = r + margin;
    float inner = fmaxf(2.0f * r, 0.15f * len); // deeper behind a face: the other side of a thin part, not a hit
    uint64_t bit = 1ull << d->group[b];
    bool hit = false;
    for (int c = 0; c < d->ncol; c++) {
        vec3 q, n;
        float sd, deficit = 0.0f; // how far short of the clearance the head is
        if (col_signed(f, c, h, rr, inner, bit, t, &q, &n, &sd)) deficit = rr - sd;
        // points along the link: the tail, then toward the head; a long link against a small collider (a wire around a
        // 5 cm sphere with 13 cm links) crossed it between the middle and the tail, so up to 4 points, a few radii apart
        int m = (int)ceilf(len / fmaxf(3.0f * r, 1e-6f));
        m = m < 2 ? 2 : (m > 4 ? 4 : m);
        for (int pass = 0; pass < m; pass++) {
            float u = 1.0f - (float)pass / (float)m;
            float need = rr - (1.0f - u) * deficit; // the clearance at u
            vec3 p = v3_add(h, v3_scale(v3_sub(*x, h), u));
            if (!col_signed(f, c, p, rr, inner, bit, t, &q, &n, &sd) || sd >= need) continue;
            vec3 dq = v3_sub(p, q);
            vec3 dir = sd >= 0 ? safe_dir(dq, n) : n;
            vec3 target = v3_add(q, v3_scale(dir, need));
            vec3 mv = v3_scale(v3_sub(target, p), 1.0f / u);
            float ml = v3_len(mv);
            if (ml > 0.5f * len) mv = v3_scale(mv, 0.5f * len / ml); // a point near the head would throw the tail
            *x = v3_add(*x, mv);
            *push_n = safe_dir(mv, n);
            hit = true;
        }
    }
    return hit;
}

// The tail out of the meshes along its way through the substep, from x0 (where it was, out of them) to x, in steps
// shorter than the bone's radius (22/11/2026, the user's BonesCollision.tlend): only where it ended was tested, and a
// thin wire's link (1 cm) moving up to half its length a substep went deeper into a collider than the "other side of a
// thin part" depth in one step, was let go there and pushed hard the next, back and forth (links turning half a turn
// in a frame). At the first hit the rest of the way goes on along the surface (what pointed into it taken out) and the
// end is tested once more.
static void collide_mesh(FrameCtx* f, int b, vec3 h, float len, vec3 x0, vec3* x, float t) {
    const Bone* bo = &f->a->bones[b];
    float r = fmaxf(bo->dyn.radius * f->ws, 1e-4f);
    vec3 end = *x, way = v3_sub(end, x0);
    float travel = v3_len(way);
    int ns = (int)ceilf(travel / r);
    ns = ns < 1 ? 1 : (ns > 8 ? 8 : ns);
    if (!(isfinite(travel))) ns = 1, x0 = end;
    for (int k = 1; k <= ns; k++) {
        vec3 at = k == ns ? end : v3_add(x0, v3_scale(way, (float)k / (float)ns)), pushed = at, n;
        if (!collide_mesh_at(f, b, h, len, &pushed, t, &n)) {
            if (k == ns) *x = at;
            continue;
        }
        vec3 rest = v3_sub(end, at);
        float into = v3_dot(rest, n);
        if (into < 0.0f) rest = v3_sub(rest, v3_scale(n, into));
        *x = v3_add(pushed, rest);
        if (k < ns) collide_mesh_at(f, b, h, len, x, t, &n);
        return;
    }
}

static void collide_bones(FrameCtx* f, int b, vec3 h, vec3* x, float* st) {
    DynRt* d = f->d;
    const Bone* bo = &f->a->bones[b];
    float r = bo->dyn.radius * f->ws;
    int di = d->dyn[b];
    const int* list = f->cand ? f->cand : d->obst;
    const int* start = f->cand ? f->cand_start : d->obst_start;
    for (int k = start[di]; k < start[di + 1]; k++) {
        int o = list[k];
        // its own chain as it is now; the other chains as they were at the start of the substep (they run in parallel)
        bool same = !d->role[o] || d->group[o] == d->group[b];
        vec3 oh = same || !f->sch ? f->ch[o] : f->sch[o], ot = same || !f->sct ? f->ct[o] : f->sct[o];
        float orad = f->cr[o];
        // a quick sphere test first: the capsules' middles against their half lengths and radii
        vec3 m1 = v3_scale(v3_add(h, *x), 0.5f), m2 = v3_scale(v3_add(oh, ot), 0.5f), dm = v3_sub(m1, m2);
        float reach = 0.5f * (v3_len(v3_sub(*x, h)) + v3_len(v3_sub(ot, oh))) + r + orad;
        if (v3_dot(dm, dm) > reach * reach) continue;
        float s, w;
        float dist2 = seg_seg_dist2(h, *x, oh, ot, &s, &w);
        float rr = r + orad;
        if (dist2 >= rr * rr || s < 0.05f) continue; // the head is pinned: only the tail side moves
        vec3 c1 = v3_add(h, v3_scale(v3_sub(*x, h), s)), c2 = v3_add(oh, v3_scale(v3_sub(ot, oh), w));
        float dist = sqrtf(dist2);
        vec3 n = safe_dir(v3_sub(c1, c2), safe_dir(v3_cross(v3_sub(*x, h), v3(0, 0, 1)), v3(1, 0, 0)));
        float pen = rr - dist;
        // two simulated bones take half each (each moves itself when its turn comes: nothing written in another chain)
        float mine = d->role[o] == 2 && w > 0.05f ? 0.5f : 1.0f;
        float push = pen * mine / s, lim = v3_len(v3_sub(*x, h)) * 0.5f;
        *x = v3_add(*x, v3_scale(n, push < lim ? push : lim));
    }
    (void)st;
}

// The driven matrix of a jiggle bone moved to its spring's head (the state e); others as they are.
static mat4 jiggle_moved(const Bone* bo, mat4 dw, const float* e) {
    if (bo->dyn.mode != BSIM_JIGGLE) return dw;
    vec3 off = v3_sub(v3(e[9], e[10], e[11]), mat_pos(dw));
    if (!(isfinite(off.x) && isfinite(off.y) && isfinite(off.z))) return dw;
    return mat4_mul(mat4_translate(off), dw);
}

// The world matrix a simulated bone shows for its state e, driven by dw (its parent's matrix and its animated local).
static mat4 bone_from_state(const Armature* a, int b, mat4 dw, const float* e) {
    dw = jiggle_moved(&a->bones[b], dw, e);
    vec3 h = mat_pos(dw), g = mat4_mul_point(dw, v3(0, bone_len(a, b), 0)), x = v3(e[0], e[1], e[2]);
    return isfinite(x.x) && isfinite(x.y) && isfinite(x.z) ? aim_twist(dw, h, g, x, e + 18) : dw;
}

// The head's spring of a jiggle bone over a substep (implicit Euler: stable at any stiffness): it follows the driven
// head h with the frequency and damping ratio of the bone, sags with the gravity, stays within its range.
static void jiggle_head(FrameCtx* f, const Bone* bo, vec3 h, float len, float* e, float dt) {
    const BoneDynamics* bd = &bo->dyn;
    vec3 hs = v3(e[9], e[10], e[11]), hv = v3(e[12], e[13], e[14]), hd = v3(e[15], e[16], e[17]);
    // the part of the driven head's motion that the spring does not keep (inertia 0: rigid with the bone)
    hs = v3_add(hs, v3_scale(v3_sub(h, hd), 1.0f - clampf(bd->inertia, 0, 1)));
    float w = 2.0f * TL_PI * fmaxf(bd->jiggle_freq, 0.01f), c = 2.0f * fmaxf(bd->jiggle_damping, 0.0f) * w;
    vec3 g = v3_scale(f->gravity, bd->jiggle_gravity * f->a->dyn.gravity);
    vec3 acc = v3_add(g, v3_scale(v3_sub(hs, h), -w * w));
    hv = v3_scale(v3_add(hv, v3_scale(acc, dt)), 1.0f / (1.0f + c * dt + w * w * dt * dt));
    float vl = v3_len(hv) * dt, vmax = 0.5f * len; // a substep never moves it more than half the bone
    if (vl > vmax) hv = v3_scale(hv, vmax / vl);
    hs = v3_add(hs, v3_scale(hv, dt));
    vec3 off = v3_sub(hs, h);
    float ol = v3_len(off), range = fmaxf(bd->jiggle_range, 0) * len;
    if (ol > range) { // on the range's sphere, the outward speed gone
        vec3 n = ol > 1e-9f ? v3_scale(off, 1.0f / ol) : v3(0, 0, 1);
        hs = v3_add(h, v3_scale(n, range));
        float out = v3_dot(hv, n);
        if (out > 0) hv = v3_sub(hv, v3_scale(n, out));
    }
    if (!(isfinite(hs.x) && isfinite(hs.y) && isfinite(hs.z) && isfinite(hv.x) && isfinite(hv.y) && isfinite(hv.z))) hs = h, hv = v3(0, 0, 0);
    e[9] = hs.x, e[10] = hs.y, e[11] = hs.z;
    e[12] = hv.x, e[13] = hv.y, e[14] = hv.z;
    e[15] = h.x, e[16] = h.y, e[17] = h.z;
}

// The head of a jiggle bone (its spring's state e, a sphere of the bone's radius) out of the other capsules and the
// meshes: with the tail's side (collide_bones / collide_mesh) the whole capsule head to tail collides. The speed into
// what it hit goes; the collision wins over the spring's range.
static void collide_head(FrameCtx* f, int b, float len, float* e, float t) {
    DynRt* d = f->d;
    const BoneDynamics* bd = &f->a->bones[b].dyn;
    float r = bd->radius * f->ws;
    if (r <= 0 || !(bd->collide_bones || (bd->collide_mesh && d->ncol))) return;
    vec3 hs = v3(e[9], e[10], e[11]), start = hs;
    if (bd->collide_bones) {
        int di = d->dyn[b];
        const int* list = f->cand ? f->cand : d->obst;
        const int* first = f->cand ? f->cand_start : d->obst_start;
        for (int k = first[di]; k < first[di + 1]; k++) {
            int o = list[k];
            bool same = !d->role[o] || d->group[o] == d->group[b];
            vec3 oh = same || !f->sch ? f->ch[o] : f->sch[o], ot = same || !f->sct ? f->ct[o] : f->sct[o];
            float rr = r + f->cr[o];
            vec3 c = v3_add(oh, v3_scale(v3_sub(ot, oh), point_seg_param(hs, oh, ot)));
            vec3 dc = v3_sub(hs, c);
            float dist2 = v3_dot(dc, dc);
            if (dist2 >= rr * rr) continue;
            float dist = sqrtf(dist2);
            vec3 n = safe_dir(dc, safe_dir(v3_cross(v3_sub(ot, oh), v3(0, 0, 1)), v3(1, 0, 0)));
            float mine = d->role[o] == 2 ? 0.5f : 1.0f; // two simulated bones take half each
            hs = v3_add(hs, v3_scale(n, (rr - dist) * mine));
        }
    }
    if (bd->collide_mesh && d->ncol) {
        float margin = f->a->dyn.margin, inner = fmaxf(2.0f * r, 0.15f * len);
        uint64_t bit = 1ull << d->group[b];
        for (int c = 0; c < d->ncol; c++) {
            vec3 q, n;
            float dist;
            if (!rpcol_closest(&d->col[c], hs, r + margin + inner, bit, t, &q, &n, &dist)) continue;
            vec3 dq = v3_sub(hs, q);
            if (v3_dot(dq, n) >= 0) {
                if (dist < r + margin) hs = v3_add(q, v3_scale(safe_dir(dq, n), r + margin));
            } else if (dist < inner) {
                hs = v3_add(q, v3_scale(n, r + margin));
            }
        }
    }
    vec3 moved = v3_sub(hs, start);
    float ml = v3_len(moved);
    if (ml <= 0 || !(isfinite(hs.x) && isfinite(hs.y) && isfinite(hs.z))) return;
    vec3 n = v3_scale(moved, 1.0f / ml), hv = v3(e[12], e[13], e[14]);
    float into = v3_dot(hv, n);
    if (into < 0) hv = v3_sub(hv, v3_scale(n, into));
    e[9] = hs.x, e[10] = hs.y, e[11] = hs.z;
    e[12] = hv.x, e[13] = hv.y, e[14] = hv.z;
}

// One substep of a simulated bone: inertia, Verlet with gravity and fields, stiffness, cone, collisions, length.
static void sim_bone(FrameCtx* f, int b, mat4 dw, float* st, float dt, float t, int step) {
    DynRt* d = f->d;
    const Bone* bo = &f->a->bones[b];
    const BoneDynamics* bd = &bo->dyn;
    float* e = st + DYN_BONE_FLOATS * d->dyn[b];
    if (bd->mode == BSIM_JIGGLE) { // the head first: the tail hangs from where the spring took it
        vec3 h0 = mat_pos(dw);
        float hl = v3_len(v3_sub(mat4_mul_point(dw, v3(0, bone_len(f->a, b), 0)), h0));
        jiggle_head(f, bo, h0, hl, e, dt);
        collide_head(f, b, hl, e, t);
        dw = jiggle_moved(bo, dw, e);
    }
    vec3 x = v3(e[0], e[1], e[2]), xp = v3(e[3], e[4], e[5]), hp = v3(e[6], e[7], e[8]);
    vec3 x_free = x;
    bool moved_free = false;
    vec3 h = mat_pos(dw), goal = mat4_mul_point(dw, v3(0, bone_len(f->a, b), 0));
    float len = v3_len(v3_sub(goal, h));
    if (len < 1e-7f) {
        x = xp = goal;
    } else {
        float k = 1.0f - clampf(bd->inertia, 0, 1); // the part that moves with the head
        vec3 dh = v3_scale(v3_sub(h, hp), k);
        x = v3_add(x, dh);
        xp = v3_add(xp, dh);
        vec3 x_start = x; // the tail where the last substep left it (out of the meshes), carried with the head
        float sub24 = dt * 24.0f;
        float damp = powf(1.0f - clampf(bd->damping, 0, 0.999f), sub24) * powf(1.0f - clampf(bd->drag, 0, 0.999f), sub24);
        vec3 v = v3_scale(v3_sub(x, xp), damp);
        float vmax = 0.5f * len; // a substep never moves the tail more than half the bone (no tunneling, no blow up)
        float vl = v3_len(v);
        if (vl > vmax) v = v3_scale(v, vmax / vl);
        vec3 acc = v3_scale(f->gravity, bd->gravity * f->a->dyn.gravity);
        if (d->world_ok && d->world.fields && bd->wind * f->a->dyn.wind != 0.0f) {
            vec3 fo = phys_world_force(&d->world, &f->weights, x, v3_scale(v, 1.0f / dt), bd->radius, 0, d->dyn[b], step);
            acc = v3_add(acc, v3_scale(fo, bd->wind * f->a->dyn.wind));
        }
        xp = x;
        x = v3_add(x, v3_add(v, v3_scale(acc, dt * dt)));
        // back toward the animated pose
        float alpha = bd->stiffness >= 1.0f ? 1.0f : 1.0f - powf(1.0f - clampf(bd->stiffness, 0, 1), sub24);
        x = v3_add(x, v3_scale(v3_sub(goal, x), alpha));
        x_free = x; // where it would go: the constraints below correct it (DFTL, after the length)
        // the cone around the animated direction
        vec3 gd = v3_scale(v3_sub(goal, h), 1.0f / len);
        vec3 xd = safe_dir(v3_sub(x, h), gd);
        float lim = clampf(bd->angle_limit, 0, TL_PI);
        // A link of a chain under a simulated link never folds back over it (#179): a real chain's links can't, and a
        // short wire with no stiffness folded and turned over itself every few frames (its frame undefined there). The
        // first link of a chain keeps its limit: a wire that points up hangs down, half a turn from its pose.
        const float FOLD_MAX = 2.44346095f; // 140°
        int par = bo->parent;
        if (bd->mode == BSIM_CHAIN && lim > FOLD_MAX && par >= 0 && par < f->a->bone_count && f->a->bones[par].dyn.enabled &&
            f->a->bones[par].dyn.mode == BSIM_CHAIN)
            lim = FOLD_MAX;
        float cosang = clampf(v3_dot(gd, xd), -1, 1);
        if (lim < TL_PI - 1e-4f && cosang < cosf(lim)) {
            vec3 ax = v3_cross(gd, xd);
            if (v3_len(ax) < 1e-6f) ax = fabsf(gd.x) < 0.9f ? v3_cross(gd, v3(1, 0, 0)) : v3_cross(gd, v3(0, 1, 0));
            float q[4];
            quat_from_axis_angle(v3_norm(ax), lim, q);
            xd = mat4_mul_dir(mat4_from_quat(q), gd);
            x = v3_add(h, v3_scale(xd, len));
        }
        x = v3_add(h, v3_scale(safe_dir(v3_sub(x, h), gd), len));
        int iters = f->a->dyn.iterations > 0 ? f->a->dyn.iterations : 1;
        vec3 x_pre = x; // before the collisions (the cone and the length done)
        for (int it = 0; it < iters; it++) { // the bones every pass, the meshes (the costlier query) on the last

            double tb0 = g_prof_on ? tl_time_seconds() : 0;
            if (bd->collide_bones && bd->radius > 0) collide_bones(f, b, h, &x, st);
            double tb1 = g_prof_on ? tl_time_seconds() : 0;
            if (it == iters - 1 && bd->collide_mesh && bd->radius > 0 && d->ncol) collide_mesh(f, b, h, len, x_start, &x, t);
            if (g_prof_on) g_prof[0] += tb1 - tb0, g_prof[1] += tl_time_seconds() - tb1;
            x = v3_add(h, v3_scale(safe_dir(v3_sub(x, h), gd), len));
        }
        // The collisions' share of the move (22/11/2026, the user's BonesCollision.tlend: wires on Dynamic / Heavy Chain
        // thrown around by the colliders, 420 links turning more than 60° in a frame, none without them). Put out of
        // what it hit, a link gained that push as speed (Verlet: x - xp) every substep and bounced back harder than it
        // came, nearly undamped on a heavy chain; and the follow-the-leader below gave the push to the link above as a
        // kick, so the whole chain went wild. The push moves the previous position too (no speed from it) and stays out
        // of the DFTL; the speed into what it hit goes and a little of the sliding (a contact, no bounce): keeping it, a
        // wire hanging on a still sphere hit it again every substep and whirled around it for ever.
        vec3 col_move = v3_sub(x, x_pre);
        float cm = v3_len(col_move);
        if (cm > 0.0f) {
            xp = v3_add(xp, col_move);
            x_free = v3_add(x_free, col_move);
            vec3 cn = v3_scale(col_move, 1.0f / cm), vel = v3_sub(x, xp);
            float vn = v3_dot(vel, cn);
            if (vn < 0.0f) vel = v3_sub(vel, v3_scale(cn, vn));
            const float CONTACT_FRICTION = 0.1f; // of the sliding speed, per substep in contact
            vn = v3_dot(vel, cn);
            vec3 vt = v3_sub(vel, v3_scale(cn, vn));
            vel = v3_add(v3_scale(cn, vn), v3_scale(vt, 1.0f - CONTACT_FRICTION));
            xp = v3_sub(x, vel);
        }
        if (!(isfinite(x.x) && isfinite(x.y) && isfinite(x.z) && isfinite(xp.x) && isfinite(xp.y) && isfinite(xp.z))) x = xp = goal;
        else moved_free = true;
    }
    // Dynamic follow-the-leader (Müller et al. 2012, "Fast Simulation of Inextensible Hair and Fur"): a link put back at
    // its length moves only itself, the link above never feels it, and that momentum out of nothing kept a chain of
    // short links with little damping whipping at the speed limit forever (#179: wires spinning wildly). The tip of the
    // link above (this link's head) gives back that correction in its velocity.
    int par = bo->parent;
    if (moved_free && bd->mode == BSIM_CHAIN && par >= 0 && par < f->a->bone_count && d->dyn[par] >= 0 && f->a->bones[par].dyn.enabled &&
        f->a->bones[par].dyn.mode == BSIM_CHAIN) {
        const float DFTL = 0.9f;
        float* ep = st + DYN_BONE_FLOATS * d->dyn[par];
        vec3 corr = v3_scale(v3_sub(x, x_free), DFTL);
        if (isfinite(corr.x) && isfinite(corr.y) && isfinite(corr.z)) ep[3] += corr.x, ep[4] += corr.y, ep[5] += corr.z;
    }
    e[0] = x.x, e[1] = x.y, e[2] = x.z;
    e[3] = xp.x, e[4] = xp.y, e[5] = xp.z;
    e[6] = h.x, e[7] = h.y, e[8] = h.z;
    mat4 out = aim_twist(dw, h, goal, x, e + 18);
    vec3 ox = v3(out.m[0], out.m[1], out.m[2]);
    float ol = v3_len(ox);
    if (ol > 1e-9f && isfinite(ol)) e[18] = ox.x / ol, e[19] = ox.y / ol, e[20] = ox.z / ol;
    set_sw(f, b, out);
}

static bool frame_begin(Scene* s, DynRt* d, FrameCtx* f) {
    memset(f, 0, sizeof *f);
    f->s = s;
    f->d = d;
    f->a = object_armature(s, &s->objects[d->object]);
    f->w = object_matrix(&s->objects[d->object]);
    if (!mat4_inverse(f->w, &f->winv)) return false;
    f->ws = world_scale(f->w);
    f->gravity = s->use_gravity ? s->gravity : v3(0, 0, 0);
    phys_weights_defaults(&f->weights);
    f->local = malloc(sizeof *f->local * (size_t)d->nb);
    f->sw = malloc(sizeof *f->sw * (size_t)d->nb);
    f->ch = malloc(sizeof *f->ch * (size_t)d->nb);
    f->ct = malloc(sizeof *f->ct * (size_t)d->nb);
    f->cr = calloc((size_t)d->nb, sizeof *f->cr);
    f->sch = malloc(sizeof *f->sch * (size_t)d->nb);
    f->sct = malloc(sizeof *f->sct * (size_t)d->nb);
    if (!f->local || !f->sw || !f->ch || !f->ct || !f->cr) {
        free(f->local), free(f->sw), free(f->ch), free(f->ct), free(f->cr);
        return false;
    }
    for (int b = 0; b < d->nb; b++) { // the capsules: animated for the bones the simulation does not move
        const Bone* bo = &f->a->bones[b];
        bool capsule = bo->dyn.radius > 0 && ((d->role[b] == 2 && bo->dyn.collide_bones) || (bo->dyn.collider && d->role[b] != 2));
        if (!capsule) continue;
        f->cr[b] = bo->dyn.radius * f->ws;
        mat4 m = mat4_mul(f->w, d->anim[b]);
        f->ch[b] = mat_pos(m);
        f->ct[b] = mat4_mul_point(m, v3(0, bone_len(f->a, b), 0));
    }
    for (int k = 0; k < d->norder; k++) {
        int b = d->order[k], p = f->a->bones[b].parent;
        mat4 inv;
        if (d->root[b] < 0 && mat4_inverse(d->anim[p], &inv)) f->local[b] = mat4_mul(inv, d->anim[b]);
        else f->local[b] = mat4_identity();
        set_sw(f, b, mat4_mul(f->w, d->anim[b]));
    }
    return true;
}

static void frame_end(FrameCtx* f) {
    free(f->local);
    free(f->sw);
    free(f->ch);
    free(f->ct);
    free(f->cr);
    free(f->cand);
    free(f->cand_start);
    free(f->sch);
    free(f->sct);
}

// The state of an animated pose (no motion): tails on their goals, roots as they are.
static void reset_state(FrameCtx* f, float* st) {
    DynRt* d = f->d;
    for (int k = 0; k < d->norder; k++) {
        int b = d->order[k];
        mat4 dw = driven(f, b, NULL, NULL, 1);
        if (d->root[b] >= 0) mat_to_trs(dw, st + d->ndyn * DYN_BONE_FLOATS + DYN_ROOT_FLOATS * d->root[b]);
        if (d->role[b] == 2) {
            float* e = st + DYN_BONE_FLOATS * d->dyn[b];
            vec3 h = mat_pos(dw), g = mat4_mul_point(dw, v3(0, bone_len(f->a, b), 0));
            e[0] = e[3] = g.x, e[1] = e[4] = g.y, e[2] = e[5] = g.z;
            e[6] = e[9] = e[15] = h.x, e[7] = e[10] = e[16] = h.y, e[8] = e[11] = e[17] = h.z;
            e[12] = e[13] = e[14] = 0;
            e[18] = e[19] = e[20] = 0; // no twist kept yet: the shortest rotation from the pose
        }
        set_sw(f, b, dw);
    }
}

// One substep of one chain (a root and the written bones below it).
static void chain_job(void* arg, int r) {
    FrameCtx* f = arg;
    DynRt* d = f->d;
    for (int k = d->chain_start[r]; k < d->chain_start[r + 1]; k++) {
        int b = d->chain[k];
        mat4 dw = driven(f, b, f->rp_prev, f->rp_cur, f->sub_t);
        if (d->role[b] == 2) sim_bone(f, b, dw, f->st, f->sub_dt, f->sub_t, f->sub_step);
        else set_sw(f, b, dw);
    }
}

// Steps st from the previous frame to this one. False when a root jumped (teleport): the caller resets.
static bool step_state(FrameCtx* f, float* st, int frame) {
    DynRt* d = f->d;
    Scene* s = f->s;
    float* roots_prev = malloc(sizeof(float) * (size_t)(d->nroot * DYN_ROOT_FLOATS + 1));
    float* roots_cur = malloc(sizeof(float) * (size_t)(d->nroot * DYN_ROOT_FLOATS + 1));
    if (!roots_prev || !roots_cur) {
        free(roots_prev), free(roots_cur);
        return false;
    }
    memcpy(roots_prev, st + d->ndyn * DYN_BONE_FLOATS, sizeof(float) * (size_t)d->nroot * DYN_ROOT_FLOATS);
    float maxlen = 0;
    for (int k = 0; k < d->norder; k++) maxlen = fmaxf(maxlen, bone_len(f->a, d->order[k]) * f->ws);
    bool jump = false;
    float maxmove = 0;
    for (int k = 0; k < d->norder; k++) {
        int b = d->order[k];
        if (d->root[b] < 0) continue;
        float* rc = roots_cur + DYN_ROOT_FLOATS * d->root[b];
        mat_to_trs(mat4_mul(f->w, d->anim[b]), rc);
        const float* rp = roots_prev + DYN_ROOT_FLOATS * d->root[b];
        float dx = rc[0] - rp[0], dy = rc[1] - rp[1], dz = rc[2] - rp[2];
        float mv = sqrtf(dx * dx + dy * dy + dz * dz);
        maxmove = fmaxf(maxmove, mv);
        if (mv > fmaxf(5.0f, 50.0f * maxlen)) jump = true;
        // the shorter way around between the two orientations
        float dot = rc[3] * rp[3] + rc[4] * rp[4] + rc[5] * rp[5] + rc[6] * rp[6];
        if (dot < 0)
            for (int j = 3; j < 7; j++) rc[j] = -rc[j];
    }
    if (jump) {
        free(roots_prev), free(roots_cur);
        return false;
    }
    float fps = s->fps > 0 ? s->fps : 24.0f;
    int nsub = f->a->dyn.substeps < 1 ? 1 : (f->a->dyn.substeps > 64 ? 64 : f->a->dyn.substeps);
    float dt = (f->a->dyn.time_scale > 0 ? f->a->dyn.time_scale : 1.0f) / fps / (float)nsub;
    // the bones as they were at the end of the last frame (the obstacles of the first substep)
    for (int k = 0; k < d->norder; k++) {
        int b = d->order[k];
        mat4 dw = driven(f, b, roots_prev, roots_prev, 1);
        if (d->role[b] == 2) {
            set_sw(f, b, bone_from_state(f->a, b, dw, st + DYN_BONE_FLOATS * d->dyn[b]));
        } else {
            set_sw(f, b, dw);
        }
    }
    // broad phase of the bone collisions for this frame: the obstacles whose capsules may come within reach (the
    // chains move at most about their lengths plus what the roots moved)
    int nob = d->ndyn ? d->obst_start[d->ndyn] : 0;
    f->cand = malloc(sizeof *f->cand * (size_t)(nob + 1));
    f->cand_start = malloc(sizeof *f->cand_start * (size_t)(d->ndyn + 1));
    if (f->cand && f->cand_start) {
        int n = 0;
        for (int k = 0; k < d->norder; k++) {
            int b = d->order[k];
            if (d->role[b] != 2) continue;
            int di = d->dyn[b];
            f->cand_start[di] = n;
            vec3 mb = v3_scale(v3_add(f->ch[b], f->ct[b]), 0.5f);
            float lb = bone_len(f->a, b) * f->ws, rb = f->a->bones[b].dyn.radius * f->ws;
            for (int j = d->obst_start[di]; j < d->obst_start[di + 1]; j++) {
                int o = d->obst[j];
                vec3 mo = v3_scale(v3_add(f->ch[o], f->ct[o]), 0.5f), dm = v3_sub(mb, mo);
                float lo = bone_len(f->a, o) * f->ws;
                float reach = 0.5f * (lb + lo) + rb + f->cr[o] + 2.0f * maxlen + 2.0f * maxmove;
                if (v3_dot(dm, dm) <= reach * reach) f->cand[n++] = o;
            }
        }
        f->cand_start[d->ndyn] = n;
    } else {
        free(f->cand), free(f->cand_start);
        f->cand = f->cand_start = NULL;
    }
    f->rp_prev = roots_prev;
    f->rp_cur = roots_cur;
    f->st = st;
    f->sub_dt = dt;
    for (int i = 1; i <= nsub; i++) {
        f->sub_t = (float)i / (float)nsub;
        f->sub_step = frame * nsub + i;
        // what the other chains see this substep, then every chain on its own (one task per root, in parallel)
        if (f->sch && f->sct)
            for (int k = 0; k < d->norder; k++) {
                int b = d->order[k];
                f->sch[b] = f->ch[b];
                f->sct[b] = f->ct[b];
            }
        if (d->nroot > 1 && d->ndyn >= 8 && !g_prof_on) tl_parallel_for(d->nroot, chain_job, f);
        else
            for (int r = 0; r < d->nroot; r++) chain_job(f, r);
    }
    memcpy(st + d->ndyn * DYN_BONE_FLOATS, roots_cur, sizeof(float) * (size_t)d->nroot * DYN_ROOT_FLOATS);
    free(roots_prev);
    free(roots_cur);
    return true;
}

// m = identity blended toward m by t (location and scale linear, rotation by slerp).
static mat4 mat_partial(mat4 m, float t) {
    vec3 loc, sc;
    mat4 rot;
    mat4_decompose(m, &loc, &rot, &sc);
    float q[4], id[4] = { 1, 0, 0, 0 }, qt[4];
    quat_from_mat4(rot, q);
    quat_normalize(q);
    if (q[0] < 0)
        for (int k = 0; k < 4; k++) q[k] = -q[k];
    quat_slerp(id, q, t, qt);
    quat_normalize(qt);
    vec3 st = v3(1 + (sc.x - 1) * t, 1 + (sc.y - 1) * t, 1 + (sc.z - 1) * t);
    return mat4_mul(mat4_translate(v3_scale(loc, t)), mat4_mul(mat4_from_quat(qt), mat4_scale(st)));
}

float rigphys_bone_influence(const Armature* a, int b) {
    return clampf(a->bones[b].dyn.influence, 0, 1) * clampf(a->dyn.influence, 0, 1);
}

// The poses the state gives with this frame's animation (f->sw), into the bones. With an influence below 1 a bone
// shows its simulated motion relative to its driven matrix, blended from none, on top of its parent's output (out):
// the chain below follows what is shown. The simulation itself (f->sw, the next frames) never sees the influence.
static void output_state(FrameCtx* f, const float* st) {
    DynRt* d = f->d;
    Armature* a = f->a;
    mat4* out = malloc(sizeof *out * (size_t)(d->nb + 1));
    bool* same = calloc((size_t)d->nb + 1, sizeof *same); // out[b] == f->sw[b] (everything up the chain at influence 1)
    for (int k = 0; k < d->norder; k++) {
        int b = d->order[k];
        mat4 dw = driven(f, b, NULL, NULL, 1);
        if (d->role[b] == 2) f->sw[b] = bone_from_state(a, b, dw, st + DYN_BONE_FLOATS * d->dyn[b]);
        else f->sw[b] = dw;
        mat4 shown = f->sw[b];
        if (out && same) {
            bool root = d->root[b] >= 0;
            bool up_same = root || same[a->bones[b].parent];
            float inf = d->role[b] == 2 ? rigphys_bone_influence(a, b) : 1.0f;
            if (up_same && inf >= 1.0f) {
                same[b] = true;
            } else {
                mat4 dwo = root ? dw : mat4_mul(out[a->bones[b].parent], f->local[b]), inv;
                if (d->role[b] != 2 || inf <= 0.0f || !mat4_inverse(dw, &inv)) shown = dwo;
                else shown = mat4_mul(dwo, mat_partial(mat4_mul(inv, f->sw[b]), inf));
            }
            out[b] = shown;
        }
        mat4 pose = mat4_mul(f->winv, shown);
        a->bones[b].pose = pose;
        d->written[b] = pose;
        d->has_written[b] = true;
        rig_pin_set(a, b, &pose); // what copies or hangs from it follows (rigphys_scene.c runs the rig again)
    }
    free(out);
    free(same);
    if (a->bbone_mat_count) armature_bbone_update(a);
}

static void show_animated(Scene* s, DynRt* d) { dyn_restore_animated(s, d); }

static uint64_t input_hash(Scene* s, DynRt* d, const Armature* a) {
    uint64_t h = 1469598103934665603ull;
    for (int b = 0; b < d->nb; b++) h = hash_mat(h, d->anim[b]);
    h = hash_mat(h, object_matrix(&s->objects[d->object]));
    for (int c = 0; c < d->ncol; c++) {
        const Object* o = &s->objects[d->col[c].object];
        h = hash_mat(h, object_matrix(o));
        if (!d->col[c].own && o->mesh >= 0) {
            const Mesh* m = &s->meshes[o->mesh];
            h = rp_hash(h, &m->deform_serial, sizeof m->deform_serial);
        }
    }
    h = rp_hash(h, &s->gravity, sizeof s->gravity);
    h = rp_hash(h, &s->use_gravity, sizeof s->use_gravity);
    if (d->world_ok) h = rp_hash(h, &d->world.key, sizeof d->world.key);
    (void)a;
    return h;
}

// The animated poses of this evaluation. The bones the simulation never writes: what the rig evaluated. A chain's
// first written bone: the same, unless it still shows the last output (the rig skipped it: nothing it reads changed, the
// saved one stands). The bones below it: forward kinematics from their channels on the animated parent (the rig would
// have built them on the simulated one; their constraints are left out).
static void read_animated(DynRt* d, Armature* a) {
    for (int b = 0; b < d->nb; b++)
        if (!d->role[b]) {
            d->anim[b] = a->bones[b].pose;
            d->has_written[b] = false;
        }
    for (int k = 0; k < d->norder; k++) {
        int b = d->order[k];
        const Bone* bo = &a->bones[b];
        if (d->root[b] >= 0) {
            mat4 pa;
            if (rig_pin_animated(a, b, &pa)) d->anim[b] = pa; // the rig ran on the physics' pose: the animated one under it
            else if (!(d->has_written[b] && memcmp(bo->pose.m, d->written[b].m, sizeof(mat4)) == 0)) d->anim[b] = bo->pose;
            continue;
        }
        const Bone* pb = &a->bones[bo->parent];
        mat4 inv;
        if (!mat4_inverse(pb->rest, &inv)) inv = mat4_identity();
        float q[4];
        memcpy(q, bo->quat, sizeof q);
        quat_normalize(q);
        mat4 base = mat4_mul(d->anim[bo->parent], mat4_mul(inv, bo->rest));
        d->anim[b] = mat4_mul(base, mat4_mul(mat4_translate(bo->loc), mat4_mul(mat4_from_quat(q), mat4_scale(bo->scale))));
    }
}

void dyn_evaluate(Scene* s, DynRt* d) {
    Armature* a = object_armature(s, &s->objects[d->object]);
    read_animated(d, a);
    int frame = s->frame_current;
    if (a->dyn.show_animated || sim_posing() == d->object) { // only the Animated layer (or posing it in Pose Mode):
                                                             // nothing simulated, the cache kept for when it comes back
        show_animated(s, d);
        return;
    }
    // force fields (wind) when some bone takes them
    bool fields = false;
    for (int k = 0; k < d->norder && !fields; k++) fields = d->role[d->order[k]] == 2 && a->bones[d->order[k]].dyn.wind != 0;
    fields = fields && a->dyn.wind != 0;
    d->world_ok = fields && phys_world_build(&d->world, s, (float)frame, PHYS_WORLD_FIELDS);
    FrameCtx f;
    if (!frame_begin(s, d, &f)) {
        show_animated(s, d);
        return;
    }
    double t0 = tl_time_seconds();
    float* st = d->state;
    uint64_t hash = input_hash(s, d, a);
    if (sim_interactive()) { // objects being moved: the frame it has, as it is
        const RpFrame* fr = rpc_at_c(&d->cache, frame);
        if (fr) output_state(&f, fr->st);
        else show_animated(s, d);
        frame_end(&f);
        return;
    }
    if (frame <= s->frame_start) {
        const RpFrame* f0 = rpc_at_c(&d->cache, frame);
        if (f0 && (f0->baked || f0->hash == hash)) {
            memcpy(st, f0->st, sizeof(float) * (size_t)d->nstate);
        } else if (!d->cache.baked) {
            reset_state(&f, st);
            if (frame == s->frame_start) {
                rpc_truncate(&d->cache, frame + 1);
                rpc_store(&d->cache, frame, hash, st);
            }
        } else {
            reset_state(&f, st);
        }
        d->live = frame;
        output_state(&f, st);
        d->shown = frame;
        frame_end(&f);
        return;
    }
    const RpFrame* fr = rpc_at_c(&d->cache, frame);
    if (fr && (fr->baked || fr->hash == hash)) {
        memcpy(st, fr->st, sizeof(float) * (size_t)d->nstate);
        d->live = frame;
        output_state(&f, st);
        d->shown = frame;
        frame_end(&f);
        return;
    }
    if (fr) rpc_truncate(&d->cache, frame); // the inputs of this frame changed: again from the one before
    const RpFrame* prev = rpc_at_c(&d->cache, frame - 1);
    if (!prev || d->cache.baked) { // a gap (catch_up fills it) or out of a bake: the animated pose
        show_animated(s, d);
        frame_end(&f);
        return;
    }
    memcpy(st, prev->st, sizeof(float) * (size_t)d->nstate);
    g_prof_on = getenv("TLENDER_RP_PROFILE") != NULL;
    memset(g_prof, 0, sizeof g_prof);
    double tc = tl_time_seconds();
    for (int c = 0; c < d->ncol; c++) {
        collider_positions(s, d, a, &d->col[c]);
        d->col[c].have_prev = false;
        rpcol_refit(&d->col[c]);
    }
    g_prof[2] = tl_time_seconds() - tc;
    if (!step_state(&f, st, frame)) reset_state(&f, st);
    if (g_prof_on)
        printf("  rigphys %d: colisão entre ossos %.2f ms, com malhas %.2f ms, atualizar as malhas %.2f ms, total %.2f ms\n", frame,
               g_prof[0] * 1e3, g_prof[1] * 1e3, g_prof[2] * 1e3, (tl_time_seconds() - t0) * 1e3);
    rpc_store(&d->cache, frame, hash, st);
    d->live = frame;
    output_state(&f, st);
    d->shown = frame;
    d->ms = (tl_time_seconds() - t0) * 1000.0;
    frame_end(&f);
}

int dyn_first_missing(const Scene* s, DynRt* d, int frame) {
    if (frame <= s->frame_start || d->cache.baked) return INT_MAX;
    const Armature* a = d->object >= 0 && d->object < s->object_count ? object_armature_c(s, &s->objects[d->object]) : NULL;
    if (a && a->dyn.show_animated) return INT_MAX; // nothing to catch up while only the Animated layer shows
    if (rpc_at_c(&d->cache, frame)) return INT_MAX;
    int last = rpc_last_contiguous(&d->cache);
    if (last < s->frame_start) return s->frame_start;
    return last + 1 < frame ? last + 1 : frame;
}

bool rigphys_bone_capsule(const Scene* s, int object, int bone, vec3* head, vec3* tail, float* radius) {
    if (object < 0 || object >= s->object_count) return false;
    const Armature* a = object_armature_c(s, &s->objects[object]);
    if (!a || bone < 0 || bone >= a->bone_count) return false;
    const Bone* b = &a->bones[bone];
    if (b->dyn.radius <= 0 || !(b->dyn.enabled || b->dyn.collider)) return false;
    mat4 w = object_matrix(&s->objects[object]);
    mat4 m = mat4_mul(w, b->pose);
    *head = mat_pos(m);
    *tail = mat4_mul_point(m, v3(0, b->length > 0 ? b->length : v3_len(v3_sub(b->tail, b->head)), 0));
    *radius = b->dyn.radius * world_scale(w);
    return true;
}

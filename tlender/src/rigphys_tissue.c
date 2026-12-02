// Muscles & Fat (rigphys.h): per-vertex offsets of the bones' muscles and fat regions (the tables, built when the
// weights or the shapes change) and, per frame, two 3 x 4 matrices per region: the muscle's bulge and slide scaled by
// its contraction, and the fat's jiggle (a damped spring per region, simulated with implicit substeps).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "platform.h"
#include "rigphys_internal.h"
#include "sim.h"

#define TIS_FLOATS 9 // per region: x, v, anchor (world)

void tis_free(TisRt* t) {
    if (!t) return;
    free(t->reg);
    free(t->vstart);
    free(t->ent);
    free(t->mats);
    free(t->state);
    rpc_free(&t->cache);
    free(t);
}

static const Modifier* tissue_mod(const Scene* s, int object) {
    int k = object >= 0 && object < s->object_count ? mods_find(s, object, MOD_TISSUE) : -1;
    return k >= 0 ? &s->mods.items[k] : NULL;
}

static bool region_wanted(const BoneTissue* t) { return t->muscle > 0 || t->fat > 0; } // the slide goes with a muscle

bool rigphys_tissue_object(const Scene* s, int object) {
    const Modifier* md = tissue_mod(s, object);
    if (!md || !(md->flags & MODF_VIEWPORT)) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->in_edit) return false;
    int ai = object_deform_armature(s, o);
    const Armature* a = ai >= 0 ? object_armature_c(s, &s->objects[ai]) : NULL;
    if (!a) return false;
    for (int b = 0; b < a->bone_count; b++)
        if (a->bones[b].deform && region_wanted(&a->bones[b].tissue)) return true;
    return false;
}

float* bone_tissue_prop(Bone* b, const char* prop) {
    if (!b || !prop) return NULL;
    if (strcmp(prop, BONESIM_INFLUENCE_PROP) == 0) return &b->dyn.influence; // the simulation's layer (Bone Simulation tab)
    if (strncmp(prop, "tissue_", 7) != 0) return NULL;
    if (strcmp(prop, "tissue_activation") == 0) return &b->tissue.activation;
    if (strcmp(prop, "tissue_muscle") == 0) return &b->tissue.muscle;
    if (strcmp(prop, "tissue_fat") == 0) return &b->tissue.fat;
    return NULL;
}

bool bone_tissue_prop_name(const char* prop) {
    return prop && (strcmp(prop, "tissue_activation") == 0 || strcmp(prop, "tissue_muscle") == 0 || strcmp(prop, "tissue_fat") == 0 ||
                    strcmp(prop, BONESIM_INFLUENCE_PROP) == 0);
}

// --- Tables ----------------------------------------------------------------------------------------------------------------

static mat4 mesh_rel(const Scene* s, int object, int arm) {
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[object]), &inv)) inv = mat4_identity();
    return mat4_mul(inv, object_matrix(&s->objects[arm]));
}

static vec3 side_dir(float angle) { return v3(sinf(angle), 0, cosf(angle)); }

static float bone_length(const Bone* b) { return v3_len(v3_sub(b->tail, b->head)); }

static uint64_t table_key(const Scene* s, int object, int arm, const Armature* a, const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    h = rp_hash(h, &m->revision, sizeof m->revision);
    h = rp_hash(h, &m->weight_revision, sizeof m->weight_revision);
    h = rp_hash(h, &m->vert_count, sizeof m->vert_count);
    h = rp_hash(h, &m, sizeof m);
    h = rp_hash(h, &a->revision, sizeof a->revision);
    h = rp_hash(h, &arm, sizeof arm);
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bo = &a->bones[b];
        bool want = bo->deform && region_wanted(&bo->tissue);
        h = rp_hash(h, &want, sizeof want);
        if (!want) continue;
        const BoneTissue* t = &bo->tissue; // the shapes only (the amounts act per frame)
        float shape[8] = { t->center, t->length, t->side, t->spread, t->fat_center, t->fat_radius, t->fat_offset, (float)bo->parent };
        h = rp_hash(h, shape, sizeof shape);
    }
    mat4 rel = mesh_rel(s, object, arm);
    for (int k = 0; k < 16; k++) {
        int64_t q = (int64_t)llroundf(rel.m[k] * 1e5f);
        h = rp_hash(h, &q, sizeof q);
    }
    return h;
}

static int find_group(const Mesh* m, const char* name) {
    for (int g = 0; g < m->vgroup_count; g++)
        if (strcmp(m->vgroups[g].name, name) == 0) return g;
    return -1;
}

typedef struct TabCtx {
    const Mesh* m;
    const Armature* a;
    TisRt* t;
    mat4 rel;
    const int* gidx;      // per region: vertex group
    const int* deform_g;  // groups of deform bones (for the totals)
    int ndg;
    uint32_t* counts;     // per vertex: entries
    SkinTissueEnt* tmp;   // per vertex x regions (pass 2: written at vstart)
    int pass;
} TabCtx;

static int vertex_entries(TabCtx* c, uint32_t v, SkinTissueEnt* out) {
    const Mesh* m = c->m;
    float total = 0;
    for (int k = 0; k < c->ndg; k++) total += m->vgroups[c->deform_g[k]].w[v];
    if (total <= 1e-6f) return 0;
    vec3 p = m->co[v];
    int n = 0;
    for (int r = 0; r < c->t->nreg; r++) {
        float w = m->vgroups[c->gidx[r]].w[v] / total;
        if (w <= 1e-4f) continue;
        const TisRegion* rg = &c->t->reg[r];
        const Bone* bo = &c->a->bones[rg->bone];
        const BoneTissue* ts = &bo->tissue;
        mat4 bm = mat4_mul(c->rel, bo->rest);
        vec3 h = v3(bm.m[12], bm.m[13], bm.m[14]);
        vec3 yv = mat4_mul_dir(bm, v3(0, bone_length(bo), 0));
        float L = v3_len(yv);
        if (L < 1e-7f) continue;
        vec3 y = v3_scale(yv, 1.0f / L);
        vec3 sd = v3_norm(mat4_mul_dir(bm, rg->side_loc));
        float tpar = v3_dot(v3_sub(p, h), y) / L;
        vec3 radial = v3_sub(v3_sub(p, h), v3_scale(y, tpar * L));
        float dist = v3_len(radial);
        // the muscle: a bump along the bone, a lobe around it
        float half = 0.5f * (ts->length > 0.01f ? ts->length : 0.01f);
        float q = (tpar - ts->center) / half;
        float g = q * q < 1 ? (1 - q * q) * (1 - q * q) : 0;
        float mask = 1;
        if (ts->spread < 0.999f && dist > 1e-7f) {
            float ang = acosf(clampf(v3_dot(v3_scale(radial, 1.0f / dist), sd), -1, 1));
            float alpha = fmaxf(ts->spread, 0.02f) * TL_PI;
            mask = ang < alpha ? 0.5f + 0.5f * cosf(TL_PI * ang / alpha) : 0;
        }
        float gm = g * mask * w;
        vec3 orad = v3_scale(radial, gm);
        vec3 oax = v3_scale(y, (ts->center - tpar) * L * gm);
        // the fat: a ball around its center
        vec3 cen = mat4_mul_point(bm, rg->center_loc);
        float R = rg->radius * v3_len(mat4_mul_dir(c->rel, v3(1, 0, 0)));
        float qf = R > 1e-7f ? v3_len(v3_sub(p, cen)) / R : 2;
        float ff = qf < 1 ? (1 - qf * qf) * (1 - qf * qf) * w : 0;
        if (gm < 1e-6f && ff < 1e-6f) continue;
        if (out) {
            SkinTissueEnt* e = &out[n];
            e->region = (uint32_t)r;
            e->fat = ff;
            e->ox = orad.x, e->oy = orad.y, e->oz = orad.z;
            e->ax = oax.x, e->ay = oax.y, e->az = oax.z;
        }
        n++;
    }
    return n;
}

static void tab_job(void* arg, int chunk) {
    TabCtx* c = arg;
    uint32_t a = (uint32_t)chunk * 4096u, e = a + 4096u < c->m->vert_count ? a + 4096u : c->m->vert_count;
    for (uint32_t v = a; v < e; v++) {
        if (c->pass == 0) c->counts[v] = (uint32_t)vertex_entries(c, v, NULL);
        else vertex_entries(c, v, c->t->ent + c->t->vstart[v]);
    }
}

static bool build_tables(const Scene* s, TisRt* t, const Armature* a, const Mesh* m) {
    free(t->reg), t->reg = NULL;
    free(t->vstart), t->vstart = NULL;
    free(t->ent), t->ent = NULL;
    free(t->mats), t->mats = NULL;
    t->nreg = 0;
    t->nent = 0;
    t->nv = m->vert_count;
    t->reg = malloc(sizeof *t->reg * (size_t)(a->bone_count + 1));
    int* gidx = malloc(sizeof *gidx * (size_t)(a->bone_count + 1));
    int* dg = malloc(sizeof *dg * (size_t)(m->vgroup_count + 1));
    if (!t->reg || !gidx || !dg) {
        free(gidx), free(dg);
        return false;
    }
    int ndg = 0;
    for (int g = 0; g < m->vgroup_count; g++) {
        int b = armature_find_bone(a, m->vgroups[g].name);
        if (b >= 0 && a->bones[b].deform) dg[ndg++] = g;
    }
    t->any_fat = false;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bo = &a->bones[b];
        if (!bo->deform || !region_wanted(&bo->tissue)) continue;
        int g = find_group(m, bo->name);
        if (g < 0) continue;
        TisRegion* r = &t->reg[t->nreg];
        memset(r, 0, sizeof *r);
        r->bone = b;
        r->child = -1;
        for (int k = 0; k < a->bone_count; k++) // the child that bends it: connected and deforming first
            if (a->bones[k].parent == b) {
                if (r->child < 0) r->child = k;
                if (a->bones[k].connected && a->bones[k].deform) {
                    r->child = k;
                    break;
                }
            }
        float len = bone_length(bo);
        r->side_loc = side_dir(bo->tissue.side);
        r->center_loc = v3_add(v3(0, bo->tissue.fat_center * len, 0), v3_scale(r->side_loc, bo->tissue.fat_offset * len));
        r->radius = fmaxf(bo->tissue.fat_radius, 0.01f) * len;
        if (r->child >= 0) {
            mat4 inv;
            if (!mat4_inverse(bo->rest, &inv)) inv = mat4_identity();
            const Bone* cb = &a->bones[r->child];
            r->child_rest_dir = v3_norm(mat4_mul_dir(inv, mat4_mul_dir(cb->rest, v3(0, 1, 0))));
        }
        t->any_fat |= bo->tissue.fat > 0;
        gidx[t->nreg++] = g;
    }
    t->vstart = malloc(sizeof *t->vstart * ((size_t)m->vert_count + 1));
    uint32_t* counts = malloc(sizeof *counts * ((size_t)m->vert_count + 1));
    t->mats = calloc((size_t)(t->nreg ? t->nreg : 1) * 24, sizeof(float));
    if (!t->vstart || !counts || !t->mats) {
        free(gidx), free(dg), free(counts);
        return false;
    }
    TabCtx c = { m, a, t, mesh_rel(s, t->object, t->arm_object), gidx, dg, ndg, counts, NULL, 0 };
    int chunks = (int)((m->vert_count + 4095u) / 4096u);
    if (t->nreg) tl_parallel_for(chunks, tab_job, &c);
    else memset(counts, 0, sizeof *counts * m->vert_count);
    uint32_t total = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        t->vstart[v] = total;
        total += counts[v];
    }
    t->vstart[m->vert_count] = total;
    t->ent = malloc(sizeof *t->ent * (total ? total : 1));
    if (!t->ent) {
        free(gidx), free(dg), free(counts);
        return false;
    }
    t->nent = total;
    c.pass = 1;
    if (t->nreg && total) tl_parallel_for(chunks, tab_job, &c);
    free(gidx), free(dg), free(counts);
    return true;
}

// --- The frame -------------------------------------------------------------------------------------------------------------

typedef struct TisFrame {
    const Armature* a;
    mat4 warm;      // the armature object's world
    mat4 wmesh_inv; // the mesh object's world inverse
    mat4 rel;
    float ws;
    vec3 gravity;
} TisFrame;

static vec3 m_pos(mat4 m) { return v3(m.m[12], m.m[13], m.m[14]); }

static mat4 rot_only(mat4 m) {
    mat4 r;
    mat4_decompose(m, NULL, &r, NULL);
    return r;
}

// A region's fat: anchor, equilibrium offset (the sag by the change of gravity) and the largest offset, world.
static void fat_targets(const TisFrame* f, const TisRegion* r, vec3* anchor, vec3* eq, float* maxoff, float* omega) {
    const Bone* bo = &f->a->bones[r->bone];
    const BoneTissue* ts = &bo->tissue;
    mat4 wp = mat4_mul(f->warm, bo->pose);
    *anchor = mat4_mul_point(wp, r->center_loc);
    float w = 2.0f * TL_PI * fmaxf(ts->fat_freq, 0.05f);
    *omega = w;
    *maxoff = fmaxf(ts->fat_max, 0) * r->radius * f->ws;
    // g - Rnow Rrest^T g: the gravity in the bone's frame changed since the rest pose (the mesh was modeled under it, with
    // the armature object upright: its rest is in armature space)
    mat4 rn = rot_only(wp), rr = rot_only(bo->rest);
    vec3 gl = v3(v3_dot(v3(rr.m[0], rr.m[1], rr.m[2]), f->gravity), v3_dot(v3(rr.m[4], rr.m[5], rr.m[6]), f->gravity),
                 v3_dot(v3(rr.m[8], rr.m[9], rr.m[10]), f->gravity));
    vec3 gnow = mat4_mul_dir(rn, gl);
    vec3 e = v3_scale(v3_sub(f->gravity, gnow), fmaxf(ts->fat_gravity, 0) / (w * w));
    float el = v3_len(e);
    if (el > *maxoff && el > 0) e = v3_scale(e, *maxoff / el);
    *eq = e;
}

static void tis_reset_state(const TisFrame* f, TisRt* t, float* st) {
    for (int r = 0; r < t->nreg; r++) {
        vec3 a, e;
        float mo, w;
        fat_targets(f, &t->reg[r], &a, &e, &mo, &w);
        float* s = st + TIS_FLOATS * r;
        vec3 x = v3_add(a, e);
        s[0] = x.x, s[1] = x.y, s[2] = x.z;
        s[3] = s[4] = s[5] = 0;
        s[6] = a.x, s[7] = a.y, s[8] = a.z;
    }
}

static bool tis_step(const TisFrame* f, TisRt* t, float* st, float fps, int nsub, float time_scale) {
    float fdt = time_scale / fps, dt = fdt / (float)nsub;
    for (int r = 0; r < t->nreg; r++) {
        const BoneTissue* ts = &f->a->bones[t->reg[r].bone].tissue;
        float* s = st + TIS_FLOATS * r;
        vec3 x = v3(s[0], s[1], s[2]), v = v3(s[3], s[4], s[5]), ap = v3(s[6], s[7], s[8]);
        vec3 ac, e;
        float maxoff, w;
        fat_targets(f, &t->reg[r], &ac, &e, &maxoff, &w);
        if (v3_len(v3_sub(ac, ap)) > fmaxf(5.0f, 50.0f * t->reg[r].radius * f->ws)) return false; // a teleport
        vec3 va = v3_scale(v3_sub(ac, ap), 1.0f / fdt);
        float z = fmaxf(ts->fat_damping, 0.0f); // implicit: stable for any damping
        float den = 1.0f + 2.0f * z * w * dt + w * w * dt * dt;
        for (int i = 1; i <= nsub; i++) {
            float tt = (float)i / (float)nsub;
            vec3 a = v3_add(ap, v3_scale(v3_sub(ac, ap), tt));
            vec3 target = v3_add(a, e);
            // implicit Euler: v' = (v + dt (-w^2 (x - target) + 2 z w va)) / (1 + 2 z w dt + w^2 dt^2)
            vec3 rhs = v3_add(v, v3_scale(v3_add(v3_scale(v3_sub(x, target), -w * w), v3_scale(va, 2.0f * z * w)), dt));
            v = v3_scale(rhs, 1.0f / den);
            x = v3_add(x, v3_scale(v, dt));
            vec3 off = v3_sub(x, a);
            float ol = v3_len(off);
            if (ol > maxoff && ol > 0) { // a soft wall: the outward part of the motion relative to the anchor goes
                vec3 n = v3_scale(off, 1.0f / ol);
                x = v3_add(a, v3_scale(n, maxoff));
                vec3 rel = v3_sub(v, va);
                float out = v3_dot(rel, n);
                if (out > 0) v = v3_sub(v, v3_scale(n, out));
            }
        }
        if (!(isfinite(x.x) && isfinite(x.y) && isfinite(x.z) && isfinite(v.x) && isfinite(v.y) && isfinite(v.z))) return false;
        s[0] = x.x, s[1] = x.y, s[2] = x.z;
        s[3] = v.x, s[4] = v.y, s[5] = v.z;
        s[6] = ac.x, s[7] = ac.y, s[8] = ac.z;
    }
    return true;
}

// The regions' matrices from the poses and the jiggle state (NULL: at rest).
static void tis_mats(const TisFrame* f, TisRt* t, const TissueSettings* ms, const float* st) {
    for (int r = 0; r < t->nreg; r++) {
        const TisRegion* rg = &t->reg[r];
        const Bone* bo = &f->a->bones[rg->bone];
        const BoneTissue* ts = &bo->tissue;
        mat4 inv;
        if (!mat4_inverse(bo->rest, &inv)) inv = mat4_identity();
        mat4 d = mat4_mul(f->rel, mat4_mul(bo->pose, inv)); // rest -> posed, mesh space
        float cf = 0;
        if (rg->child >= 0) {
            mat4 pinv;
            if (mat4_inverse(bo->pose, &pinv)) {
                vec3 cd = v3_norm(mat4_mul_dir(pinv, mat4_mul_dir(f->a->bones[rg->child].pose, v3(0, 1, 0))));
                cf = v3_dot(v3_sub(cd, rg->child_rest_dir), rg->side_loc);
            }
        }
        float c = clampf(ts->flex * cf + ts->activation, -1, 1);
        float m = ts->muscle * (c >= 0 ? c : 0.5f * ts->volume * c) * ms->muscle;
        float k = c * (0.5f * ts->slide * ms->slide + 0.5f * ts->volume * ts->muscle * ms->muscle);
        vec3 j = v3(0, 0, 0);
        if (st && ts->fat > 0) {
            const float* s = st + TIS_FLOATS * r;
            vec3 a = v3(s[6], s[7], s[8]);
            j = v3_scale(mat4_mul_dir(f->wmesh_inv, v3_sub(v3(s[0], s[1], s[2]), a)), ts->fat * ms->fat);
        }
        float* o = t->mats + 24 * r;
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 3; col++) {
                float rv = d.m[col * 4 + row];
                o[row * 4 + col] = m * rv;
                o[12 + row * 4 + col] = k * rv;
            }
            o[row * 4 + 3] = v3_get(j, row);
            o[12 + row * 4 + 3] = 0;
        }
    }
}

static uint64_t tis_input_hash(const TisFrame* f, const TisRt* t, const Scene* s) {
    uint64_t h = 1469598103934665603ull;
    for (int r = 0; r < t->nreg; r++) {
        mat4 wp = mat4_mul(f->warm, f->a->bones[t->reg[r].bone].pose);
        h = rp_hash(h, wp.m, sizeof wp.m);
    }
    h = rp_hash(h, &s->gravity, sizeof s->gravity);
    h = rp_hash(h, &s->use_gravity, sizeof s->use_gravity);
    return h;
}

static uint64_t tis_sim_key(const Scene* s, const TisRt* t, const Armature* a, const TissueSettings* ms) {
    uint64_t h = t->table_key;
    h = rp_hash(h, ms, sizeof *ms);
    h = rp_hash(h, &s->frame_start, sizeof s->frame_start);
    h = rp_hash(h, &s->fps, sizeof s->fps);
    for (int r = 0; r < t->nreg; r++) {
        const BoneTissue* ts = &a->bones[t->reg[r].bone].tissue;
        float sim[6] = { ts->fat > 0 ? 1.0f : 0.0f, ts->fat_freq, ts->fat_damping, ts->fat_gravity, ts->fat_max, ts->fat_radius };
        h = rp_hash(h, sim, sizeof sim);
    }
    return h;
}

void tis_evaluate(Scene* s, TisRt* t) {
    double t0 = tl_time_seconds();
    const Object* o = &s->objects[t->object];
    Mesh* m = &s->meshes[o->mesh];
    t->arm_object = object_deform_armature(s, o);
    const Armature* a = object_armature_c(s, &s->objects[t->arm_object]);
    const Modifier* md = tissue_mod(s, t->object);
    uint64_t key = table_key(s, t->object, t->arm_object, a, m);
    if (key != t->table_key || !t->vstart || t->nv != m->vert_count) {
        t->table_key = key;
        if (!build_tables(s, t, a, m)) {
            t->nreg = 0;
            t->nent = 0;
        }
    }
    TisFrame f;
    f.a = a;
    f.warm = object_matrix(&s->objects[t->arm_object]);
    if (!mat4_inverse(object_matrix(o), &f.wmesh_inv)) f.wmesh_inv = mat4_identity();
    f.rel = mat4_mul(f.wmesh_inv, f.warm);
    f.ws = cbrtf(fabsf(mat4_det3(f.warm))) + 1e-12f;
    f.gravity = s->use_gravity ? s->gravity : v3(0, 0, 0);
    const float* st_show = NULL;
    if (t->any_fat && t->nreg) {
        int nst = t->nreg * TIS_FLOATS;
        if (t->nstate != nst) {
            free(t->state);
            t->state = calloc((size_t)nst, sizeof *t->state);
            t->nstate = t->state ? nst : 0;
        }
        uint64_t sk = tis_sim_key(s, t, a, &md->tissue);
        if (sk != t->sim_key || t->cache.nfloat != nst) {
            t->sim_key = sk;
            rpc_init(&t->cache, s->frame_start, nst);
        }
        int frame = s->frame_current;
        uint64_t hash = tis_input_hash(&f, t, s);
        const RpFrame* fr = rpc_at_c(&t->cache, frame);
        if (t->state && sim_interactive()) {
            if (fr) st_show = fr->st;
            else tis_reset_state(&f, t, t->state), st_show = t->state;
        } else if (t->state && frame <= s->frame_start) {
            if (fr && (fr->baked || fr->hash == hash)) {
                memcpy(t->state, fr->st, sizeof(float) * (size_t)nst);
            } else {
                tis_reset_state(&f, t, t->state);
                if (frame == s->frame_start && !t->cache.baked) {
                    rpc_truncate(&t->cache, frame + 1);
                    rpc_store(&t->cache, frame, hash, t->state);
                }
            }
            st_show = t->state;
        } else if (t->state && fr && (fr->baked || fr->hash == hash)) {
            memcpy(t->state, fr->st, sizeof(float) * (size_t)nst);
            st_show = t->state;
        } else if (t->state) {
            if (fr) rpc_truncate(&t->cache, frame);
            const RpFrame* prev = rpc_at_c(&t->cache, frame - 1);
            if (prev && !t->cache.baked) {
                memcpy(t->state, prev->st, sizeof(float) * (size_t)nst);
                float fps = s->fps > 0 ? s->fps : 24.0f;
                int nsub = md->tissue.substeps < 1 ? 1 : (md->tissue.substeps > 64 ? 64 : md->tissue.substeps);
                if (!tis_step(&f, t, t->state, fps, nsub, md->tissue.time_scale > 0 ? md->tissue.time_scale : 1.0f))
                    tis_reset_state(&f, t, t->state);
                rpc_store(&t->cache, frame, hash, t->state);
            } else { // a gap: at rest until catch_up fills it
                tis_reset_state(&f, t, t->state);
            }
            st_show = t->state;
        }
        t->live = frame;
    }
    if (t->nreg) tis_mats(&f, t, &md->tissue, st_show);
    t->frame_key = t->nreg ? rp_hash(t->table_key, t->mats, sizeof(float) * 24 * (size_t)t->nreg) : 0;
    t->ms = (tl_time_seconds() - t0) * 1000.0;
}

int tis_first_missing(const Scene* s, TisRt* t, int frame) {
    if (!t->any_fat || frame <= s->frame_start || t->cache.baked) return INT_MAX;
    if (rpc_at_c(&t->cache, frame)) return INT_MAX;
    int last = rpc_last_contiguous(&t->cache);
    if (last < s->frame_start) return s->frame_start;
    return last + 1 < frame ? last + 1 : frame;
}

// --- Public ----------------------------------------------------------------------------------------------------------------

uint64_t rigphys_tissue_frame_key(const Scene* s, int object) {
    RigPhysRt* rt = rp_runtime(s, false);
    TisRt* t = rt ? rp_tis_find(rt, object) : NULL;
    return t ? t->frame_key : 0;
}

void rigphys_tissue_apply(const Scene* s, int object, const Mesh* m, vec3* co) {
    RigPhysRt* rt = rp_runtime(s, false);
    TisRt* t = rt ? rp_tis_find(rt, object) : NULL;
    if (!t || !t->nreg || !t->nent || t->nv != m->vert_count) return;
    SkinTissueTables tt = { t->nv, t->nent, (uint32_t)t->nreg, t->vstart, t->ent };
    skin_tissue_apply(&tt, t->mats, co);
}

bool rigphys_tissue_gpu_tables(const Scene* s, int object, const Mesh* m, SkinTissueTables* out, uint64_t* key) {
    RigPhysRt* rt = rp_runtime(s, false);
    TisRt* t = rt ? rp_tis_find(rt, object) : NULL;
    if (!t || !t->nreg || !t->nent || t->nv != m->vert_count) return false;
    *out = (SkinTissueTables){ t->nv, t->nent, (uint32_t)t->nreg, t->vstart, t->ent };
    *key = rp_hash(t->table_key, &t->nent, sizeof t->nent);
    return true;
}

int rigphys_tissue_region_mats(const Scene* s, int object, const float** mats) {
    RigPhysRt* rt = rp_runtime(s, false);
    TisRt* t = rt ? rp_tis_find(rt, object) : NULL;
    if (!t || !t->nreg) return 0;
    *mats = t->mats;
    return t->nreg;
}

int rigphys_tissue_regions(const Scene* s, int object, vec3* center, float* radius, int* kind, int cap) {
    RigPhysRt* rt = rp_runtime(s, false);
    TisRt* t = rt ? rp_tis_find(rt, object) : NULL;
    if (!t || t->arm_object < 0 || t->arm_object >= s->object_count) return 0;
    const Armature* a = object_armature_c(s, &s->objects[t->arm_object]);
    if (!a) return 0;
    mat4 w = object_matrix(&s->objects[t->arm_object]);
    float ws = cbrtf(fabsf(mat4_det3(w)));
    int n = 0;
    for (int r = 0; r < t->nreg && n < cap; r++) {
        const TisRegion* rg = &t->reg[r];
        const Bone* bo = &a->bones[rg->bone];
        mat4 wp = mat4_mul(w, bo->pose);
        float len = bone_length(bo);
        if (bo->tissue.muscle > 0 && n < cap) {
            center[n] = mat4_mul_point(wp, v3_add(v3(0, bo->tissue.center * len, 0), v3_scale(rg->side_loc, 0.15f * len)));
            radius[n] = 0.25f * bo->tissue.length * len * ws;
            kind[n++] = 0;
        }
        if (bo->tissue.fat > 0 && n < cap) {
            center[n] = mat4_mul_point(wp, rg->center_loc);
            radius[n] = rg->radius * ws;
            kind[n++] = 1;
        }
    }
    return n;
}

// The general path (a stack that makes geometry): the tissue as a stage of its own.
static uint64_t stage_key(Scene* s, int object, const Modifier* md, uint64_t h) {
    (void)md;
    uint64_t k = rigphys_tissue_frame_key(s, object);
    return rp_hash(h, &k, sizeof k);
}

static bool stage_run(Scene* s, int object, const Modifier* md, const Mesh* in, Mesh* out, bool render) {
    (void)md;
    (void)render;
    const Object* o = &s->objects[object];
    if (o->mesh < 0 || in->vert_count != s->meshes[o->mesh].vert_count || !rigphys_tissue_object(s, object)) return false;
    RigPhysRt* rt = rp_runtime(s, false);
    TisRt* t = rt ? rp_tis_find(rt, object) : NULL;
    if (!t || !t->nent) return false;
    mod_copy_mesh(out, in);
    rigphys_tissue_apply(s, object, &s->meshes[o->mesh], out->co);
    mesh_update_positions(out);
    return true;
}

void rigphys_tissue_register_stage(void) {
    ModStageHook h = { stage_key, stage_run };
    mods_register_stage(MOD_TISSUE, &h);
}

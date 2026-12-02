// Crowds in the path tracers (crowd.h): every agent's parts as mesh instances (render.c's particle instances) at its
// matrix, each with a mesh of its pose made from the type's pose cache (the same blend as the viewport's shader).
// Agents in the same pose (times rounded to 1/8 frame) share one mesh; the meshes are shallow copies of the source
// meshes (their topology, materials and attributes) with their own positions and corner normals.
#include "crowd_internal.h"

#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "particles.h"
#include "platform.h"
#include "scene.h"

typedef struct PoseKey {
    int32_t agent; // -1: shared by every agent in this pose; an agent whose legs the foot IK moves has its own
    int16_t crowd, type, part, n;
    int16_t clip[CROWD_POSE_SAMPLES];
    int32_t time[CROWD_POSE_SAMPLES]; // 1/8 frame
    int16_t w[CROWD_POSE_SAMPLES];    // 1/1024
} PoseKey;

typedef struct Made {
    PoseKey key;
    CrowdPose pose;              // the pose made (its times rounded)
    CrowdLegIK ik;               // its legs on the ground (ik.on)
    const CrowdTypeCache* cache;
    const Mesh* src;
    Mesh* mesh;                  // made on the threads after every agent was seen
} Made;

static struct {
    Made* made;
    int n, cap;
    int* table;   // open addressing: index into made, -1
    int table_cap;
} g_cr;

void crowd_render_free(void) {
    for (int i = 0; i < g_cr.n; i++) {
        Mesh* m = g_cr.made[i].mesh;
        if (!m) continue;
        free(m->co);
        free(m->rverts);
        free(m);
    }
    free(g_cr.made);
    free(g_cr.table);
    memset(&g_cr, 0, sizeof g_cr);
}

int crowd_render_mesh_count(void) { return g_cr.n; }

static uint64_t key_hash(const PoseKey* k) {
    const unsigned char* p = (const unsigned char*)k;
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < sizeof *k; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static bool table_grow(void) {
    int cap = g_cr.table_cap ? g_cr.table_cap * 2 : 1024;
    int* t = malloc(sizeof(int) * (size_t)cap);
    if (!t) return false;
    memset(t, 0xff, sizeof(int) * (size_t)cap);
    for (int i = 0; i < g_cr.n; i++) {
        uint64_t h = key_hash(&g_cr.made[i].key);
        int at = (int)(h & (uint64_t)(cap - 1));
        while (t[at] >= 0) at = (at + 1) & (cap - 1);
        t[at] = i;
    }
    free(g_cr.table);
    g_cr.table = t;
    g_cr.table_cap = cap;
    return true;
}

// The mesh of a part at a pose: its index among the meshes to make (a new one, or the one of the same pose).
static int pose_mesh(const Scene* s, const CrowdTypeCache* c, int crowd, int type, int part, const CrowdPose* pose,
                     const CrowdLegIK* ik, int agent) {
    PoseKey k;
    memset(&k, 0, sizeof k);
    k.agent = ik && ik->on ? agent : -1;
    k.crowd = (int16_t)crowd, k.type = (int16_t)type, k.part = (int16_t)part, k.n = (int16_t)pose->n;
    CrowdPose q; // the pose with its times rounded (what is made)
    memset(&q, 0, sizeof q);
    q.n = pose->n;
    for (int i = 0; i < pose->n && i < CROWD_POSE_SAMPLES; i++) {
        k.clip[i] = pose->clip[i];
        k.time[i] = (int32_t)lroundf(pose->time[i] * 8.0f);
        k.w[i] = (int16_t)lroundf(pose->w[i] * 1024.0f);
        q.clip[i] = pose->clip[i];
        q.time[i] = (float)k.time[i] / 8.0f;
        q.w[i] = (float)k.w[i] / 1024.0f;
    }
    if (g_cr.n * 2 >= g_cr.table_cap && !table_grow()) return -1;
    uint64_t h = key_hash(&k);
    int at = (int)(h & (uint64_t)(g_cr.table_cap - 1));
    while (g_cr.table[at] >= 0) {
        if (memcmp(&g_cr.made[g_cr.table[at]].key, &k, sizeof k) == 0) return g_cr.table[at];
        at = (at + 1) & (g_cr.table_cap - 1);
    }
    const CrowdPart* p = &c->parts[part];
    const Object* o = &s->objects[p->object];
    if (s->meshes[o->mesh].loop_count != p->corners) return -1;
    if (g_cr.n == g_cr.cap) {
        int cap = g_cr.cap ? g_cr.cap * 2 : 256;
        Made* nm = realloc(g_cr.made, sizeof *nm * (size_t)cap);
        if (!nm) return -1;
        g_cr.made = nm;
        g_cr.cap = cap;
    }
    Made* md = &g_cr.made[g_cr.n];
    memset(md, 0, sizeof *md);
    md->key = k;
    md->pose = q;
    if (ik && ik->on) md->ik = *ik;
    md->cache = c;
    md->src = &s->meshes[o->mesh];
    g_cr.table[at] = g_cr.n;
    return g_cr.n++;
}

// The mesh of a pose (on a worker thread).
static void make_mesh(void* arg, int index) {
    (void)arg;
    Made* md = &g_cr.made[index];
    const Mesh* src = md->src;
    const CrowdPart* p = &md->cache->parts[md->key.part];
    Mesh* m = malloc(sizeof *m);
    float* buf = malloc(sizeof(float) * 6 * (size_t)p->corners);
    if (!m || !buf) {
        free(m);
        free(buf);
        return;
    }
    *m = *src; // its topology, UVs, materials, attributes (shared, read only)
    m->co = malloc(sizeof *m->co * (size_t)(src->vert_count ? src->vert_count : 1));
    m->rverts = malloc(sizeof *m->rverts * (size_t)p->corners);
    m->deformed = NULL;
    if (!m->co || !m->rverts) {
        free(m->co);
        free(m->rverts);
        free(m);
        free(buf);
        return;
    }
    m->vert_cap = src->vert_count;
    m->rvert_count = m->rvert_cap = p->corners;
    float* pos = buf;
    float* nrm = buf + 3 * (size_t)p->corners;
    crowd_part_pose(md->cache, md->key.part, &md->pose, pos, nrm);
    crowd_part_apply_ik(md->cache, md->key.part, &md->ik, pos, nrm);
    for (uint32_t l = 0; l < p->corners; l++) {
        memcpy(m->rverts[l].pos, pos + l * 3, sizeof(float) * 3);
        memcpy(m->rverts[l].nrm, nrm + l * 3, sizeof(float) * 3);
        m->co[src->loops[l]] = v3(pos[l * 3], pos[l * 3 + 1], pos[l * 3 + 2]);
    }
    free(buf);
    md->mesh = m;
}

// The agent's matrix: on its place, turned by its heading, tilted toward the ground's normal, scaled.
static mat4 agent_matrix(const CrowdAgentFrame* a) {
    vec3 u = v3_norm(v3(a->tilt[0], a->tilt[1], 1.0f));
    vec3 f0 = v3(cosf(a->heading), sinf(a->heading), 0.0f);
    vec3 l = v3_norm(v3_cross(u, f0));
    vec3 f = v3_cross(l, u);
    mat4 m = mat4_identity();
    float sc = a->scale;
    m.m[0] = f.x * sc, m.m[1] = f.y * sc, m.m[2] = f.z * sc;
    m.m[4] = l.x * sc, m.m[5] = l.y * sc, m.m[6] = l.z * sc;
    m.m[8] = u.x * sc, m.m[9] = u.y * sc, m.m[10] = u.z * sc;
    m.m[12] = a->pos.x, m.m[13] = a->pos.y, m.m[14] = a->pos.z;
    return m;
}

int crowd_render_instances(Scene* s, bool render, ParticleInstance** inst, int* ninst) {
    crowd_render_free();
    int added = 0, first = *ninst;
    int count = crowd_count(s);
    for (int i = 0; i < count; i++) {
        int n = 0, n2 = 0;
        const CrowdAgentFrame* f = crowd_frame(s, i, s->frame_current, &n);
        const CrowdDesc* d = NULL;
        crowd_current(s, i, &n2, &d);
        if (!f || !d || !n || !(render ? d->show_render : d->show_viewport)) continue;
        const CrowdTypeCache* caches[CROWD_MAX_TYPES];
        size_t parts = 0;
        for (int k = 0; k < d->type_count; k++) caches[k] = crowd_type_cache(s, i, k);
        size_t per_type[CROWD_MAX_TYPES] = { 0 }; // instances of an agent: one per part, or per slot of a part of many
        for (int k = 0; k < d->type_count; k++)
            for (int p = 0; caches[k] && p < caches[k]->part_count; p++) {
                const CrowdPart* pt = &caches[k]->parts[p];
                int used = 0;
                for (int sl = 0; sl < pt->slots; sl++) used += pt->slot_count[sl] > 0;
                per_type[k] += pt->slots > 1 && used > 1 ? (size_t)used : 1;
            }
        for (int a = 0; a < n; a++)
            if (f[a].type < d->type_count && caches[f[a].type]) parts += per_type[f[a].type];
        if (!parts) continue;
        ParticleInstance* all = realloc(*inst, sizeof *all * ((size_t)*ninst + parts));
        if (!all) continue;
        *inst = all;
        for (int a = 0; a < n; a++) {
            const CrowdAgentFrame* ag = &f[a];
            const CrowdTypeCache* c = ag->type < d->type_count ? caches[ag->type] : NULL;
            if (!c) continue;
            const CrowdTypeDesc* ty = &d->types[ag->type];
            float tint[2], tints[CROWD_MAX_TINTS][3];
            crowd_agent_tint(ty, ag->seed, tint);
            for (int t = 0; t < c->tint_count; t++) crowd_tint_of(ty, c, t, ag->seed, tints[t]);
            CrowdLegIK ik;
            crowd_leg_ik(c, d, ag, 1.0f, &ik); // the render: every agent's feet on the ground
            mat4 M = agent_matrix(ag);
            for (int p = 0; p < c->part_count; p++) {
                const CrowdPart* pt = &c->parts[p];
                int mi = pose_mesh(s, c, i, ag->type, p, &ag->pose, &ik, a);
                if (mi < 0) continue;
                int used = 0;
                for (int sl = 0; sl < pt->slots; sl++) used += pt->slot_count[sl] > 0;
                bool split = pt->slots > 1 && used > 1;
                for (int sl = 0; sl < (split ? pt->slots : 1); sl++) {
                    if (split && !pt->slot_count[sl]) continue;
                    int cs = split ? sl : 0; // the slot whose color it takes
                    if (!split)
                        for (int q = 0; q < pt->slots; q++)
                            if (pt->slot_count[q]) {
                                cs = q;
                                break;
                            }
                    ParticleInstance* pi = &(*inst)[(*ninst)++];
                    memset(pi, 0, sizeof *pi);
                    pi->m = M;
                    pi->object = pt->object;
                    pi->particle = true;
                    pi->particle_color = true; // a part without material: the agent's color
                    pi->slot_mask = split ? 1u << sl : 0;
                    pi->tinted = pt->slot_mat[cs] >= 0; // its material's colors: the agent's
                    pi->mesh = (const Mesh*)(intptr_t)(mi + 1); // the made mesh's index until it is made
                    float col[3];
                    if (pt->slot_tint[cs] < c->tint_count) memcpy(col, tints[pt->slot_tint[cs]], sizeof col);
                    else crowd_tint_color(tint, pt->slot_color[cs], col);
                    pi->info[0] = (float)a;                                                  // index
                    pi->info[1] = crowd_rand01(ag->seed, 21);                                // random
                    pi->info[2] = (float)(s->frame_current - d->start);                      // age
                    pi->info[3] = (float)(d->end - d->start + 1);                            // lifetime
                    pi->info[4] = ag->pos.x, pi->info[5] = ag->pos.y, pi->info[6] = ag->pos.z; // location
                    pi->info[7] = ag->scale;                                                 // size
                    pi->info[8] = cosf(ag->heading) * ag->speed, pi->info[9] = sinf(ag->heading) * ag->speed, pi->info[10] = 0.0f;
                    pi->info[14] = col[0], pi->info[15] = col[1], pi->info[16] = col[2];     // color
                    added++;
                }
            }
        }
    }
    // the meshes of the poses, on the threads; then the instances point at them (one that failed goes)
    if (g_cr.n > 1) tl_parallel_for(g_cr.n, make_mesh, NULL);
    else if (g_cr.n == 1) make_mesh(NULL, 0);
    int w = first;
    for (int k = first; k < *ninst; k++) {
        int mi = (int)(intptr_t)(*inst)[k].mesh - 1;
        if (mi < 0 || mi >= g_cr.n || !g_cr.made[mi].mesh) {
            added--;
            continue;
        }
        (*inst)[w] = (*inst)[k];
        (*inst)[w].mesh = g_cr.made[mi].mesh;
        w++;
    }
    *ninst = w;
    return added;
}

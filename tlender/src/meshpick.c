// Mesh picking: face -> bone regions, the control of each bone, and rays against the shown (deformed) meshes.
#include "meshpick.h"

#include <float.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "platform.h"

static MeshPickStats g_stats;
MeshPickStats meshpick_stats(void) { return g_stats; }

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

static uint64_t fnv_str(uint64_t h, const char* s) { return fnv(h, s, strlen(s) + 1); }

// Plain comparisons: MSVC calls a library function for fminf / fmaxf, which made the BVH build 5x slower.
static inline float mnf(float a, float b) { return a < b ? a : b; }
static inline float mxf(float a, float b) { return a > b ? a : b; }
static inline vec3 v3_mn(vec3 a, vec3 b) { return v3(mnf(a.x, b.x), mnf(a.y, b.y), mnf(a.z, b.z)); }
static inline vec3 v3_mx(vec3 a, vec3 b) { return v3(mxf(a.x, b.x), mxf(a.y, b.y), mxf(a.z, b.z)); }

// ---------------------------------------------------------------------------
// Parallel loops: the range is cut in chunks taken by every core
// ---------------------------------------------------------------------------

typedef void (*RangeFn)(void* ctx, uint32_t begin, uint32_t end);

typedef struct ParJob {
    RangeFn fn;
    void* ctx;
    uint32_t n, chunk;
    volatile int32_t next;
} ParJob;

static int par_worker(void* arg) {
    ParJob* j = arg;
    for (;;) {
        uint32_t i = (uint32_t)(tl_atomic_add(&j->next, 1) - 1);
        uint64_t begin = (uint64_t)i * j->chunk;
        if (begin >= j->n) break;
        uint64_t end = begin + j->chunk;
        j->fn(j->ctx, (uint32_t)begin, end < j->n ? (uint32_t)end : j->n);
    }
    return 0;
}

static void parallel_for(uint32_t n, uint32_t chunk, RangeFn fn, void* ctx) {
    if (!n) return;
    int threads = tl_cpu_count();
    uint32_t chunks = (n + chunk - 1) / chunk;
    if (threads > (int)chunks) threads = (int)chunks;
    if (threads > 64) threads = 64;
    if (threads <= 1) {
        fn(ctx, 0, n);
        return;
    }
    ParJob j = { fn, ctx, n, chunk, 0 };
    TlThread* t[64];
    int started = 0;
    for (int i = 0; i < threads - 1; i++)
        if ((t[started] = tl_thread_start(par_worker, &j)) != NULL) started++;
    par_worker(&j);
    for (int i = 0; i < started; i++) tl_thread_join(t[i]);
}

// ---------------------------------------------------------------------------
// Positions, controls and which meshes take part
// ---------------------------------------------------------------------------

const vec3* pick_deformed_positions(const Scene* s, const Object* o, uint32_t* count, uint64_t* key) {
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    const Mesh* m = &s->meshes[o->mesh];
    const Mesh* d = object_eval_mesh(s, o);
    if (!d || d->vert_count != m->vert_count) d = m;
    uint64_t h = 1469598103934665603ull;
    const void* ptr = d;
    h = fnv(h, &ptr, sizeof ptr);
    h = fnv(h, &d->revision, sizeof d->revision);
    h = fnv(h, &d->vert_count, sizeof d->vert_count);
    if (d != m) h = fnv(h, &m->deform_serial, sizeof m->deform_serial);
    if (count) *count = d->vert_count;
    if (key) *key = h;
    return d->co;
}

static bool follow_type(int type) { return type == CON_COPY_TRANSFORMS || type == CON_COPY_ROTATION || type == CON_CHILD_OF; }

// The bone a constraint makes this bone follow whole (Copy Transforms / Copy Rotation / Child Of, mostly on), -1. The
// last one of the stack wins, as in Blender (an IK/FK switch: the FK copy at 1, then the IK copy driven 0..1 over it).
// switched: the bone has more than one such constraint (which one leads depends on the switch). A shown control's Child
// Of is its space switch (c_foot_ik.l under c_traj), not what moves it: only for deforming or hidden bones.
static int followed_target(const Armature* a, int b, bool* switched) {
    const Bone* bone = &a->bones[b];
    bool control = !bone->deform && armature_bone_visible(a, b);
    int found = -1, n = 0;
    for (int c = 0; c < bone->con_count; c++) {
        const BoneConstraint* k = &bone->cons[c];
        if (!k->enabled || !follow_type(k->type) || (control && k->type == CON_CHILD_OF)) continue;
        int t = armature_find_bone(a, k->target);
        if (t < 0 || t == b) continue;
        n++;
        if (k->influence >= 0.5f) found = t;
    }
    if (switched) *switched = n > 1;
    return found;
}

// The IK control that moves this bone: the target of an IK (on, mostly) on the bone or on a descendant whose chain
// reaches it (chain 0: up to the root), -1.
static int ik_target(const Armature* a, int b) {
    for (int d = 0; d < a->bone_count; d++) {
        const Bone* bone = &a->bones[d];
        for (int c = 0; c < bone->con_count; c++) {
            const BoneConstraint* k = &bone->cons[c];
            if (k->type != CON_IK || !k->enabled || k->influence < 0.5f || !k->target[0] || k->target_obj[0]) continue;
            int t = armature_find_bone(a, k->target);
            if (t < 0 || t == b) continue;
            int cur = d;
            for (int i = 0; cur >= 0 && cur < a->bone_count && (k->chain <= 0 || i < k->chain); i++, cur = a->bones[cur].parent)
                if (cur == b) return t;
        }
    }
    return -1;
}

// The bone a hidden bone aims at (Stretch To / Damped Track, on): Auto-Rig Pro's twist bones stretch to a helper under
// the limb they follow. -1.
static int aim_target(const Armature* a, int b) {
    const Bone* bone = &a->bones[b];
    for (int c = bone->con_count - 1; c >= 0; c--) {
        const BoneConstraint* k = &bone->cons[c];
        if (!k->enabled || k->influence < 0.5f || (k->type != CON_STRETCH_TO && k->type != CON_DAMPED_TRACK)) continue;
        int t = armature_find_bone(a, k->target);
        if (t >= 0 && t != b) return t;
    }
    return -1;
}

// A bone that carries a big part of the rig (a quarter of its bones under it): the root, the hips. Never a control
// found by going up (it would move the whole character).
static bool carries_rig(const Armature* a, int p) {
    int under = 0;
    for (int d = 0; d < a->bone_count && under * 4 <= a->bone_count; d++)
        for (int q = a->bones[d].parent, g = 0; q >= 0 && q < a->bone_count && g < a->bone_count; q = a->bones[q].parent, g++)
            if (q == p) {
                under++;
                break;
            }
    return under * 4 > a->bone_count;
}

// The control that moves a bone now, from the rig itself, in this order: the active IK to its control; the leading
// Copy Transforms / Copy Rotation / Child Of; a hidden bone's aim (Stretch To / Damped Track); the non-deforming parent of
// a deforming bone (DEF -> MCH -> CTRL); a hidden helper's parent (an MCH under its control: Auto-Rig Pro's foot_ik.l
// under c_foot_ik.l), never up to a bone that carries the rig. dynamic: the answer goes through an IK or a switch (it
// changes with the IK/FK switch: never stored).
static int auto_control(const Armature* a, int b, bool* dynamic) {
    bool dyn = false;
    int cur = b;
    for (int guard = 0; guard < 24; guard++) {
        int t = ik_target(a, cur);
        if (t >= 0) {
            dyn = true;
            cur = t;
            continue;
        }
        bool sw = false;
        t = followed_target(a, cur, &sw);
        dyn = dyn || sw;
        if (t >= 0) {
            cur = t;
            continue;
        }
        bool hidden = !armature_bone_visible(a, cur);
        if (hidden && (t = aim_target(a, cur)) >= 0) {
            cur = t;
            continue;
        }
        int p = a->bones[cur].parent;
        if (p < 0 || p >= a->bone_count) break;
        if (a->bones[cur].deform && !a->bones[p].deform) {
            cur = p;
            continue;
        }
        if (hidden && !carries_rig(a, p)) {
            cur = p;
            continue;
        }
        break;
    }
    if (dynamic) *dynamic = dyn;
    return cur;
}

int meshpick_control(const Armature* a, int bone) {
    if (bone < 0 || bone >= a->bone_count) return -1;
    if (!a->bones[bone].pick_bone[0]) return auto_control(a, bone, NULL); // nothing chosen: the rig decides
    for (int step = 0; step < 8; step++) {
        int next = armature_find_bone(a, a->bones[bone].pick_bone);
        if (next < 0 || next == bone) break;
        bone = next;
    }
    return bone;
}

// Stores the control of every deforming bone; one that changes with an IK/FK switch is left empty (meshpick_control
// finds it each time from the rig, so the click follows the switch).
int meshpick_detect_controls(Armature* a) {
    int changed = 0;
    for (int d = 0; d < a->bone_count; d++) {
        if (!a->bones[d].deform) continue;
        bool dyn = false;
        int cur = auto_control(a, d, &dyn);
        const char* name = cur != d && !dyn ? a->bones[cur].name : "";
        if (strcmp(a->bones[d].pick_bone, name) != 0) {
            snprintf(a->bones[d].pick_bone, sizeof a->bones[d].pick_bone, "%s", name);
            changed++;
        }
    }
    return changed;
}

// Parent bone of a mesh parented to a bone of arm, -1.
static int parent_bone(const Scene* s, const Object* o, int arm) {
    if (o->parent != arm || o->parent_type != PARENT_BONE) return -1;
    const Armature* a = object_armature_c(s, &s->objects[arm]);
    return a ? armature_find_bone(a, o->parent_bone) : -1;
}

bool meshpick_uses(const Scene* s, int object, int arm) {
    if (object < 0 || object >= s->object_count || arm < 0 || arm >= s->object_count) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || !o->visible || !object_armature_c(s, &s->objects[arm])) return false;
    if (object_deform_armature(s, o) == arm && s->meshes[o->mesh].vgroup_count > 0) return true;
    return parent_bone(s, o, arm) >= 0;
}

// ---------------------------------------------------------------------------
// Runtime per mesh object
// ---------------------------------------------------------------------------

typedef struct PickNode {
    float lo[3], hi[3];
    uint32_t first; // leaf: first entry of order; inner: left child (the right one follows it)
    uint32_t count; // triangles of a leaf, 0 for an inner node
} PickNode;

struct PickMesh {
    int object;
    // Topology: the mesh's triangles as vertex triples, and the face of each
    uint64_t topo_key;
    uint32_t (*tv)[3];
    uint32_t* tface;
    const uint32_t* rindices; // the mesh's (render vertex triples), for the highlight
    uint32_t tri_count;
    // Face -> control bone, and the triangles grouped by control (bone_count + 2 starts; the last group: no control)
    uint64_t table_key;
    int32_t* face_ctrl;
    uint32_t face_count;
    uint32_t* hl_idx;
    uint32_t* hl_first;
    int hl_groups;
    // BVH over the triangles (built once per topology, refitted when the positions change)
    uint64_t bvh_topo, pos_key;
    PickNode* nodes;
    uint32_t node_count;
    uint32_t* order;
};

static void pickmesh_free(PickMesh* p) {
    free(p->tv);
    free(p->tface);
    free(p->face_ctrl);
    free(p->hl_idx);
    free(p->hl_first);
    free(p->nodes);
    free(p->order);
    memset(p, 0, sizeof *p);
    p->object = -1;
}

void meshpick_free(MeshPick* mp) {
    for (int i = 0; i < mp->count; i++) pickmesh_free(&mp->meshes[i]);
    free(mp->meshes);
    memset(mp, 0, sizeof *mp);
}

static PickMesh* pickmesh_get(MeshPick* mp, int object) {
    for (int i = 0; i < mp->count; i++)
        if (mp->meshes[i].object == object) return &mp->meshes[i];
    for (int i = 0; i < mp->count; i++) // a free slot
        if (mp->meshes[i].object < 0) {
            mp->meshes[i].object = object;
            return &mp->meshes[i];
        }
    if (mp->count == mp->cap) {
        int cap = mp->cap ? mp->cap * 2 : 4;
        PickMesh* n = realloc(mp->meshes, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        mp->meshes = n;
        mp->cap = cap;
    }
    PickMesh* p = &mp->meshes[mp->count++];
    memset(p, 0, sizeof *p);
    p->object = object;
    return p;
}

static const PickMesh* pickmesh_find(const MeshPick* mp, int object) {
    for (int i = 0; i < mp->count; i++)
        if (mp->meshes[i].object == object) return &mp->meshes[i];
    return NULL;
}

// Triangles of the mesh as vertex triples: a render vertex is a face corner (render vertex i = loop i).
static bool sync_topology(PickMesh* p, const Mesh* m) {
    uint64_t key = 1469598103934665603ull;
    const void* ptr = m;
    key = fnv(key, &ptr, sizeof ptr);
    key = fnv(key, &m->revision, sizeof m->revision);
    key = fnv(key, &m->tri_count, sizeof m->tri_count);
    key = fnv(key, &m->loop_count, sizeof m->loop_count);
    p->rindices = m->rindices;
    if (p->tv && p->topo_key == key) return true;
    free(p->tv);
    free(p->tface);
    p->tv = malloc(sizeof *p->tv * (m->tri_count ? m->tri_count : 1));
    p->tface = malloc(sizeof *p->tface * (m->tri_count ? m->tri_count : 1));
    p->tri_count = 0;
    p->topo_key = 0;
    if (!p->tv || !p->tface) return false;
    for (uint32_t t = 0; t < m->tri_count; t++) {
        for (int k = 0; k < 3; k++) {
            uint32_t rv = m->rindices[t * 3 + k];
            p->tv[t][k] = rv < m->loop_count ? m->loops[rv] : 0;
        }
        p->tface[t] = m->tri_face[t];
    }
    p->tri_count = m->tri_count;
    p->topo_key = key;
    p->bvh_topo = 0; // the BVH follows
    p->table_key = 0;
    return true;
}

// --- Face table ---------------------------------------------------------------------------------------------------

typedef struct TableJob {
    const Mesh* m;
    const int* gmap;      // vertex group -> deform bone, -1
    const int* manual;    // pick name index -> bone, -1
    const int* ctrl;      // bone -> control
    int rigid_bone;       // mesh parented to a bone: its region, else -1
    int32_t* out;
} TableJob;

// Deform bone with the largest weight summed over the face's vertices, -1 (ties: the lower bone index).
static int face_region(const Mesh* m, const int* gmap, uint32_t f) {
    int bones[48];
    float sums[48];
    int n = 0;
    uint32_t s = m->face_start[f], fs = m->face_size[f];
    for (uint32_t i = 0; i < fs; i++) {
        uint32_t v = m->loops[s + i];
        for (uint32_t k = m->infl_start[v]; k < m->infl_start[v + 1]; k++) {
            int b = gmap[m->infl_group[k]];
            if (b < 0) continue;
            int j = 0;
            while (j < n && bones[j] != b) j++;
            if (j == n) {
                if (n == 48) continue;
                bones[n] = b;
                sums[n++] = 0.0f;
            }
            sums[j] += m->infl_w[k];
        }
    }
    int best = -1;
    float bw = 0.0f;
    for (int j = 0; j < n; j++)
        if (sums[j] > bw || (sums[j] == bw && best >= 0 && bones[j] < best)) {
            bw = sums[j];
            best = bones[j];
        }
    return best;
}

static void table_range(void* ctx, uint32_t begin, uint32_t end) {
    const TableJob* j = ctx;
    const Mesh* m = j->m;
    for (uint32_t f = begin; f < end; f++) {
        int region = -1;
        uint16_t k = m->face_pick ? m->face_pick[f] : 0;
        if (k && (int)k <= m->pick_name_count) region = j->manual[k - 1];
        if (region < 0) region = j->rigid_bone >= 0 ? j->rigid_bone : face_region(m, j->gmap, f);
        j->out[f] = region >= 0 ? j->ctrl[region] : -1;
    }
}

static uint64_t table_key(const Scene* s, const Object* o, const Mesh* m, const Armature* a, int rigid) {
    uint64_t h = 1469598103934665603ull;
    const void* ptr = m;
    h = fnv(h, &ptr, sizeof ptr);
    h = fnv(h, &m->revision, sizeof m->revision);
    h = fnv(h, &m->face_count, sizeof m->face_count);
    h = fnv(h, &m->weight_revision, sizeof m->weight_revision);
    h = fnv(h, &m->vgroup_count, sizeof m->vgroup_count);
    h = fnv(h, &m->pick_revision, sizeof m->pick_revision);
    h = fnv(h, &a->revision, sizeof a->revision);
    h = fnv(h, &a->bone_count, sizeof a->bone_count);
    h = fnv(h, &rigid, sizeof rigid);
    for (int b = 0; b < a->bone_count; b++) { // names, deform flags and controls: cheap, and covers every edit
        const Bone* bone = &a->bones[b];
        h = fnv_str(h, bone->name);
        h = fnv_str(h, bone->pick_bone);
        h = fnv(h, &bone->deform, sizeof bone->deform);
        for (int c = 0; c < bone->con_count; c++) { // the automatic controls follow the IK/FK switches
            uint8_t on = bone->cons[c].enabled && bone->cons[c].influence >= 0.5f;
            h = fnv(h, &on, 1);
        }
        uint8_t shown = armature_bone_visible(a, b); // and the shown bones (hidden helpers lead to their controls)
        h = fnv(h, &shown, 1);
    }
    if (rigid < 0)
        for (int g = 0; g < m->vgroup_count; g++) h = fnv_str(h, m->vgroups[g].name);
    (void)s;
    (void)o;
    return h;
}

// The face table and the highlight groups, redone when their key changes.
static bool sync_table(PickMesh* p, Scene* s, const Object* o, int arm) {
    Mesh* m = &s->meshes[o->mesh];
    const Armature* a = object_armature_c(s, &s->objects[arm]);
    if (!a) return false;
    int rigid = object_deform_armature(s, o) == arm && m->vgroup_count > 0 ? -1 : parent_bone(s, o, arm);
    uint64_t key = table_key(s, o, m, a, rigid);
    if (p->face_ctrl && p->table_key == key && p->face_count == m->face_count) return true;
    double t0 = tl_time_seconds();
    p->table_key = 0;
    free(p->face_ctrl);
    p->face_ctrl = malloc(sizeof *p->face_ctrl * (m->face_count ? m->face_count : 1));
    p->face_count = 0;
    int nb = a->bone_count;
    int* gmap = malloc(sizeof *gmap * (size_t)(m->vgroup_count + 1));
    int* manual = malloc(sizeof *manual * (size_t)(m->pick_name_count + 1));
    int* ctrl = malloc(sizeof *ctrl * (size_t)(nb + 1));
    bool ok = p->face_ctrl && gmap && manual && ctrl;
    if (ok) {
        if (rigid < 0) mesh_update_influences(m);
        for (int g = 0; g < m->vgroup_count; g++) {
            int b = armature_find_bone(a, m->vgroups[g].name);
            gmap[g] = b >= 0 && a->bones[b].deform ? b : -1;
        }
        for (int k = 0; k < m->pick_name_count; k++) manual[k] = armature_find_bone(a, m->pick_names[k]);
        for (int b = 0; b < nb; b++) ctrl[b] = meshpick_control(a, b);
        ok = rigid >= 0 || (m->infl_valid && m->infl_verts == m->vert_count);
    }
    if (ok) {
        TableJob j = { m, gmap, manual, ctrl, rigid, p->face_ctrl };
        parallel_for(m->face_count, 4096, table_range, &j);
        p->face_count = m->face_count;
    }
    free(gmap);
    free(manual);
    free(ctrl);
    // Highlight: the triangles grouped by control (counting sort), bone_count + 1 groups and the starts.
    free(p->hl_idx);
    free(p->hl_first);
    p->hl_idx = NULL;
    p->hl_first = NULL;
    p->hl_groups = 0;
    if (ok && p->tri_count) {
        p->hl_idx = malloc(sizeof *p->hl_idx * 3 * p->tri_count);
        p->hl_first = calloc((size_t)nb + 2, sizeof *p->hl_first);
        if (p->hl_idx && p->hl_first) {
            uint32_t* fill = calloc((size_t)nb + 2, sizeof *fill);
            if (fill) {
                for (uint32_t t = 0; t < p->tri_count; t++) {
                    int c = p->tface[t] < p->face_count ? p->face_ctrl[p->tface[t]] : -1;
                    p->hl_first[(c >= 0 ? c : nb) + 1]++;
                }
                for (int g = 0; g <= nb; g++) p->hl_first[g + 1] += p->hl_first[g];
                memcpy(fill, p->hl_first, sizeof *fill * ((size_t)nb + 2));
                for (uint32_t t = 0; t < p->tri_count; t++) {
                    int c = p->tface[t] < p->face_count ? p->face_ctrl[p->tface[t]] : -1;
                    uint32_t at = fill[c >= 0 ? c : nb]++;
                    memcpy(&p->hl_idx[at * 3], &p->rindices[t * 3], sizeof(uint32_t) * 3);
                }
                p->hl_groups = nb + 1;
                free(fill);
            }
        }
    }
    if (ok) p->table_key = key;
    g_stats.table_ms = (tl_time_seconds() - t0) * 1000.0;
    return ok;
}

// --- BVH ----------------------------------------------------------------------------------------------------------

// Build records: a triangle's box and index, partitioned in place, so every level reads memory in order.
typedef struct BuildRec {
    float lo[3], hi[3];
    uint32_t tri, pad;
} BuildRec;

typedef struct BuildCtx {
    PickMesh* p;
    const vec3* pos;
    BuildRec* rec;
    volatile int32_t next_node;
    uint32_t node_cap;
    volatile int32_t tasks; // threads spawned so far (at most BVH_MAX_TASKS - 1)
} BuildCtx;

static void tri_bounds_range(void* arg, uint32_t begin, uint32_t end) {
    BuildCtx* c = arg;
    const PickMesh* p = c->p;
    for (uint32_t t = begin; t < end; t++) {
        vec3 a = c->pos[p->tv[t][0]], b = c->pos[p->tv[t][1]], d = c->pos[p->tv[t][2]];
        vec3 lo = v3_mn(a, v3_mn(b, d)), hi = v3_mx(a, v3_mx(b, d));
        BuildRec* r = &c->rec[t];
        r->lo[0] = lo.x, r->lo[1] = lo.y, r->lo[2] = lo.z;
        r->hi[0] = hi.x, r->hi[1] = hi.y, r->hi[2] = hi.z;
        r->tri = t;
        r->pad = 0;
    }
}

static float box_area(const float lo[3], const float hi[3]) {
    float dx = hi[0] - lo[0], dy = hi[1] - lo[1], dz = hi[2] - lo[2];
    if (dx < 0.0f) return 0.0f;
    return dx * dy + dy * dz + dz * dx;
}

#define BVH_LEAF 4
#define BVH_BINS 12
#define BVH_BLOCK 256 // nodes a thread takes at once: threads never write next to each other (no false sharing)
#define BVH_MAX_TASKS 64

// Node slots of one thread, taken from the shared array a block at a time. A thread takes a fresh block when it
// starts, so children always land after their parent (blocks are handed out in increasing order). Unused slots keep
// count = UINT32_MAX.
typedef struct NodeBlock {
    uint32_t next, end;
} NodeBlock;

static bool node_pair(BuildCtx* c, NodeBlock* nb, uint32_t* out) {
    if (nb->next + 2 > nb->end) {
        uint32_t start = (uint32_t)(tl_atomic_add(&c->next_node, BVH_BLOCK) - BVH_BLOCK);
        if (start + BVH_BLOCK > c->node_cap) return false;
        nb->next = start;
        nb->end = start + BVH_BLOCK;
    }
    *out = nb->next;
    nb->next += 2;
    return true;
}

typedef struct BuildTask {
    BuildCtx* c;
    uint32_t node, begin, end;
} BuildTask;

static void build_node(BuildCtx* c, NodeBlock* nb, uint32_t ni, uint32_t begin, uint32_t end);

static int build_thread(void* arg) {
    BuildTask* t = arg;
    NodeBlock nb = { 0, 0 };
    build_node(t->c, &nb, t->node, t->begin, t->end);
    return 0;
}

// Binned SAH along the widest centroid axis (centroids kept doubled: lo + hi).
static void build_node(BuildCtx* c, NodeBlock* nb, uint32_t ni, uint32_t begin, uint32_t end) {
    BuildRec* r = c->rec;
    PickNode* node = &c->p->nodes[ni];
    float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    float clo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, chi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (uint32_t i = begin; i < end; i++)
        for (int k = 0; k < 3; k++) {
            float cc = r[i].lo[k] + r[i].hi[k];
            lo[k] = mnf(lo[k], r[i].lo[k]);
            hi[k] = mxf(hi[k], r[i].hi[k]);
            clo[k] = mnf(clo[k], cc);
            chi[k] = mxf(chi[k], cc);
        }
    memcpy(node->lo, lo, sizeof lo);
    memcpy(node->hi, hi, sizeof hi);
    uint32_t n = end - begin;
    int axis = 0;
    for (int k = 1; k < 3; k++)
        if (chi[k] - clo[k] > chi[axis] - clo[axis]) axis = k;
    float extent = chi[axis] - clo[axis];
    if (n <= BVH_LEAF || extent <= 0.0f) {
        node->first = begin;
        node->count = n;
        return;
    }
    uint32_t bin_n[BVH_BINS] = { 0 };
    float bin_lo[BVH_BINS][3], bin_hi[BVH_BINS][3];
    for (int b = 0; b < BVH_BINS; b++)
        for (int k = 0; k < 3; k++) bin_lo[b][k] = FLT_MAX, bin_hi[b][k] = -FLT_MAX;
    float scale = (float)BVH_BINS / extent, base = clo[axis];
    for (uint32_t i = begin; i < end; i++) {
        int b = (int)((r[i].lo[axis] + r[i].hi[axis] - base) * scale);
        if (b >= BVH_BINS) b = BVH_BINS - 1;
        bin_n[b]++;
        for (int k = 0; k < 3; k++) {
            bin_lo[b][k] = mnf(bin_lo[b][k], r[i].lo[k]);
            bin_hi[b][k] = mxf(bin_hi[b][k], r[i].hi[k]);
        }
    }
    float right_area[BVH_BINS];
    uint32_t right_n[BVH_BINS];
    float rlo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, rhi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    uint32_t rn = 0;
    for (int b = BVH_BINS - 1; b > 0; b--) {
        rn += bin_n[b];
        for (int k = 0; k < 3; k++) rlo[k] = mnf(rlo[k], bin_lo[b][k]), rhi[k] = mxf(rhi[k], bin_hi[b][k]);
        right_n[b] = rn;
        right_area[b] = box_area(rlo, rhi);
    }
    float llo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, lhi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
    uint32_t ln = 0;
    float best = FLT_MAX;
    int split = -1;
    for (int b = 0; b < BVH_BINS - 1; b++) {
        ln += bin_n[b];
        for (int k = 0; k < 3; k++) llo[k] = mnf(llo[k], bin_lo[b][k]), lhi[k] = mxf(lhi[k], bin_hi[b][k]);
        if (!ln || !right_n[b + 1]) continue;
        float cost = box_area(llo, lhi) * (float)ln + right_area[b + 1] * (float)right_n[b + 1];
        if (cost < best) {
            best = cost;
            split = b;
        }
    }
    uint32_t mid = begin;
    if (split >= 0) {
        uint32_t i = begin, j = end;
        while (i < j) {
            int b = (int)((r[i].lo[axis] + r[i].hi[axis] - base) * scale);
            if (b >= BVH_BINS) b = BVH_BINS - 1;
            if (b <= split) {
                i++;
            } else {
                BuildRec t = r[i];
                r[i] = r[--j];
                r[j] = t;
            }
        }
        mid = i;
    }
    if (mid == begin || mid == end) mid = begin + n / 2; // all centroids in one bin: any halving keeps valid boxes
    uint32_t left;
    if (!node_pair(c, nb, &left)) { // out of slots (cannot happen with the capacity given): a big leaf
        node->first = begin;
        node->count = n;
        return;
    }
    node->first = left;
    node->count = 0;
    // Big halves go to their own thread while the budget lasts (an uneven split keeps spawning deeper down).
    if (n > 16384 && tl_atomic_load(&c->tasks) < BVH_MAX_TASKS - 1 && tl_atomic_add(&c->tasks, 1) < BVH_MAX_TASKS) {
        BuildTask task = { c, left, begin, mid };
        TlThread* th = tl_thread_start(build_thread, &task);
        build_node(c, nb, left + 1, mid, end);
        if (th) tl_thread_join(th);
        else build_node(c, nb, left, begin, mid);
        return;
    }
    build_node(c, nb, left, begin, mid);
    build_node(c, nb, left + 1, mid, end);
}

typedef struct RefitCtx {
    PickMesh* p;
    const vec3* pos;
} RefitCtx;

static void refit_leaves(void* arg, uint32_t begin, uint32_t end) {
    RefitCtx* c = arg;
    PickMesh* p = c->p;
    for (uint32_t ni = begin; ni < end; ni++) {
        PickNode* node = &p->nodes[ni];
        if (!node->count || node->count == UINT32_MAX) continue;
        vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (uint32_t i = node->first; i < node->first + node->count; i++) {
            const uint32_t* tv = p->tv[p->order[i]];
            for (int k = 0; k < 3; k++) {
                lo = v3_mn(lo, c->pos[tv[k]]);
                hi = v3_mx(hi, c->pos[tv[k]]);
            }
        }
        node->lo[0] = lo.x, node->lo[1] = lo.y, node->lo[2] = lo.z;
        node->hi[0] = hi.x, node->hi[1] = hi.y, node->hi[2] = hi.z;
    }
}

// The BVH of the shown positions: built for a new topology, refitted (the same tree, new boxes) for new positions.
// Children always come after their parent in the node array, so inner boxes are refitted backward.
static bool sync_bvh(PickMesh* p, const vec3* pos, uint64_t pos_key) {
    if (!p->tri_count) return false;
    if (p->nodes && p->bvh_topo == p->topo_key) {
        if (p->pos_key == pos_key) return true;
        double t0 = tl_time_seconds();
        RefitCtx rc = { p, pos };
        parallel_for(p->node_count, 8192, refit_leaves, &rc);
        for (uint32_t ni = p->node_count; ni-- > 0;) {
            PickNode* node = &p->nodes[ni];
            if (node->count) continue; // leaves, and unused slots (UINT32_MAX)
            const PickNode *l = &p->nodes[node->first], *r = &p->nodes[node->first + 1];
            for (int k = 0; k < 3; k++) {
                node->lo[k] = mnf(l->lo[k], r->lo[k]);
                node->hi[k] = mxf(l->hi[k], r->hi[k]);
            }
        }
        p->pos_key = pos_key;
        g_stats.refit_ms = (tl_time_seconds() - t0) * 1000.0;
        return true;
    }
    double t0 = tl_time_seconds();
    free(p->nodes);
    free(p->order);
    uint32_t n = p->tri_count, cap = 2 * n + 1 + BVH_BLOCK * (BVH_MAX_TASKS + 1);
    p->nodes = malloc(sizeof *p->nodes * cap);
    p->order = malloc(sizeof *p->order * n);
    BuildCtx c = { p, pos, malloc(sizeof(BuildRec) * n), 1, cap, 0 };
    bool ok = p->nodes && p->order && c.rec;
    if (ok) {
        memset(p->nodes, 0xFF, sizeof *p->nodes * cap); // unused slots: count UINT32_MAX
        parallel_for(n, 16384, tri_bounds_range, &c);
        NodeBlock nb = { 0, 0 };
        build_node(&c, &nb, 0, 0, n);
        for (uint32_t i = 0; i < n; i++) p->order[i] = c.rec[i].tri;
        p->node_count = (uint32_t)c.next_node < cap ? (uint32_t)c.next_node : cap;
        p->bvh_topo = p->topo_key;
        p->pos_key = pos_key;
    } else {
        free(p->nodes);
        free(p->order);
        p->nodes = NULL;
        p->order = NULL;
        p->node_count = 0;
    }
    free(c.rec);
    g_stats.bvh_ms = (tl_time_seconds() - t0) * 1000.0;
    g_stats.bvh_nodes = p->node_count;
    return ok;
}

static bool ray_box(const PickNode* n, vec3 ro, vec3 inv, float tmax, float* tenter) {
    float t0 = 0.0f, t1 = tmax;
    const float o[3] = { ro.x, ro.y, ro.z }, id[3] = { inv.x, inv.y, inv.z };
    for (int k = 0; k < 3; k++) {
        float a = (n->lo[k] - o[k]) * id[k], b = (n->hi[k] - o[k]) * id[k];
        if (a > b) {
            float t = a;
            a = b;
            b = t;
        }
        t0 = a > t0 ? a : t0;
        t1 = b < t1 ? b : t1;
        if (t0 > t1) return false;
    }
    *tenter = t0;
    return true;
}

// Nearest triangle along the ray (object space); returns t or -1, *tri the triangle.
static float bvh_ray(const PickMesh* p, const vec3* pos, vec3 ro, vec3 rd, uint32_t* tri) {
    vec3 inv = v3(1.0f / (fabsf(rd.x) > 1e-20f ? rd.x : 1e-20f), 1.0f / (fabsf(rd.y) > 1e-20f ? rd.y : 1e-20f),
                  1.0f / (fabsf(rd.z) > 1e-20f ? rd.z : 1e-20f));
    float best = FLT_MAX, te;
    uint32_t stack[64];
    int sp = 0;
    if (!ray_box(&p->nodes[0], ro, inv, best, &te)) return -1.0f;
    stack[sp++] = 0;
    while (sp) {
        const PickNode* n = &p->nodes[stack[--sp]];
        if (n->count) {
            for (uint32_t i = n->first; i < n->first + n->count; i++) {
                uint32_t t = p->order[i];
                vec3 v0 = pos[p->tv[t][0]];
                vec3 e1 = v3_sub(pos[p->tv[t][1]], v0), e2 = v3_sub(pos[p->tv[t][2]], v0);
                vec3 pv = v3_cross(rd, e2);
                float det = v3_dot(e1, pv);
                if (fabsf(det) < 1e-12f) continue; // as mesh_ray_hit
                float id = 1.0f / det;
                vec3 tv = v3_sub(ro, v0);
                float u = v3_dot(tv, pv) * id;
                if (u < 0.0f || u > 1.0f) continue;
                vec3 qv = v3_cross(tv, e1);
                float v = v3_dot(rd, qv) * id;
                if (v < 0.0f || u + v > 1.0f) continue;
                float d = v3_dot(e2, qv) * id;
                if (d > 0.0f && d < best) {
                    best = d;
                    *tri = t;
                }
            }
            continue;
        }
        const PickNode *l = &p->nodes[n->first], *r = &p->nodes[n->first + 1];
        float tl, tr;
        bool hl = ray_box(l, ro, inv, best, &tl), hr = ray_box(r, ro, inv, best, &tr);
        if (sp > 60) continue; // cannot happen with a sane tree; never overflow
        if (hl && hr) { // the nearer child is popped first
            stack[sp++] = tl < tr ? n->first + 1 : n->first;
            stack[sp++] = tl < tr ? n->first : n->first + 1;
        } else if (hl) {
            stack[sp++] = n->first;
        } else if (hr) {
            stack[sp++] = n->first + 1;
        }
    }
    return best < FLT_MAX ? best : -1.0f;
}

// ---------------------------------------------------------------------------
// Queries
// ---------------------------------------------------------------------------

static PickMesh* prepare(MeshPick* mp, Scene* s, int arm, int object, bool bvh) {
    if (!meshpick_uses(s, object, arm)) return NULL;
    const Object* o = &s->objects[object];
    PickMesh* p = pickmesh_get(mp, object);
    if (!p || !sync_topology(p, &s->meshes[o->mesh]) || !sync_table(p, s, o, arm)) return NULL;
    if (bvh) {
        uint32_t count = 0;
        uint64_t key = 0;
        const vec3* pos = pick_deformed_positions(s, o, &count, &key);
        if (!pos || count != s->meshes[o->mesh].vert_count || !sync_bvh(p, pos, key)) return NULL;
    }
    return p;
}

const int32_t* meshpick_face_controls(MeshPick* mp, Scene* s, int arm, int object) {
    PickMesh* p = prepare(mp, s, arm, object, false);
    return p ? p->face_ctrl : NULL;
}

// Visible control bones of a face, best first: its region's control, then the controls of the other deform bones
// weighting its vertices, by summed weight.
static int face_candidates(const Scene* s, const Object* o, const PickMesh* p, const Armature* a, uint32_t f, int* out) {
    int n = 0;
    int first = f < p->face_count ? p->face_ctrl[f] : -1;
    if (first >= 0 && armature_bone_selectable(a, first)) out[n++] = first;
    const Mesh* m = &s->meshes[o->mesh];
    if (object_deform_armature(s, o) < 0 || !m->infl_valid || m->infl_verts != m->vert_count) return n;
    int bones[48];
    float sums[48];
    int nb = 0;
    uint32_t st = m->face_start[f];
    for (uint32_t i = 0; i < m->face_size[f]; i++) {
        uint32_t v = m->loops[st + i];
        for (uint32_t k = m->infl_start[v]; k < m->infl_start[v + 1]; k++) {
            int b = armature_find_bone(a, m->vgroups[m->infl_group[k]].name);
            if (b < 0 || !a->bones[b].deform) continue;
            int j = 0;
            while (j < nb && bones[j] != b) j++;
            if (j == nb) {
                if (nb == 48) continue;
                bones[nb] = b;
                sums[nb++] = 0.0f;
            }
            sums[j] += m->infl_w[k];
        }
    }
    for (int i = 1; i < nb; i++) // by summed weight, heaviest first (insertion sort: few bones)
        for (int j = i; j > 0 && sums[j] > sums[j - 1]; j--) {
            float ts = sums[j];
            sums[j] = sums[j - 1];
            sums[j - 1] = ts;
            int tb = bones[j];
            bones[j] = bones[j - 1];
            bones[j - 1] = tb;
        }
    for (int i = 0; i < nb && n < MESHPICK_MAX_CANDIDATES; i++) {
        int c = meshpick_control(a, bones[i]);
        if (c < 0 || !armature_bone_selectable(a, c)) continue;
        bool seen = false;
        for (int j = 0; j < n && !seen; j++) seen = out[j] == c;
        if (!seen) out[n++] = c;
    }
    return n;
}

bool meshpick_ray(MeshPick* mp, Scene* s, int arm, vec3 ro, vec3 rd, MeshPickHit* hit) {
    memset(hit, 0, sizeof *hit);
    hit->object = -1;
    const Armature* a = arm >= 0 && arm < s->object_count ? object_armature_c(s, &s->objects[arm]) : NULL;
    if (!a) return false;
    float best = FLT_MAX;
    for (int i = 0; i < s->object_count; i++) {
        PickMesh* p = prepare(mp, s, arm, i, true);
        if (!p) continue;
        const Object* o = &s->objects[i];
        mat4 inv;
        if (!mat4_inverse(object_matrix(o), &inv)) continue;
        // The local direction is not renormalized, so t stays in units of the world ray.
        uint32_t count = 0, tri = 0;
        const vec3* pos = pick_deformed_positions(s, o, &count, NULL);
        float t = bvh_ray(p, pos, mat4_mul_point(inv, ro), mat4_mul_dir(inv, rd), &tri);
        if (t < 0.0f || t >= best) continue;
        best = t;
        hit->object = i;
        hit->face = p->tface[tri];
        hit->t = t;
    }
    if (hit->object < 0) return false;
    const PickMesh* p = pickmesh_find(mp, hit->object);
    hit->count = face_candidates(s, &s->objects[hit->object], p, a, hit->face, hit->bones);
    return true;
}

bool meshpick_highlight(const MeshPick* mp, int object, int bone, const uint32_t** idx, uint32_t* idx_count,
                        uint64_t* key, uint32_t* first, uint32_t* count) {
    const PickMesh* p = pickmesh_find(mp, object);
    if (!p || !p->hl_idx || !p->hl_first || !p->table_key || bone < 0 || bone >= p->hl_groups) return false;
    *idx = p->hl_idx;
    *idx_count = p->tri_count * 3;
    *key = p->table_key ^ (p->topo_key * 31u);
    *first = p->hl_first[bone] * 3;
    *count = (p->hl_first[bone + 1] - p->hl_first[bone]) * 3;
    return true;
}

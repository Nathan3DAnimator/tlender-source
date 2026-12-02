// Construction history (history.h, plan item MI29).
#include "history.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_local.h"
#include "mesh_topo.h"
#include "shapekey.h"

// ---------------------------------------------------------------------------
// Keys, nodes, sets
// ---------------------------------------------------------------------------

static uint64_t fnv(uint64_t h, const void* data, size_t n) {
    const unsigned char* p = data;
    for (size_t i = 0; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}

uint64_t history_mesh_key(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    h = fnv(h, &m->vert_count, sizeof m->vert_count);
    h = fnv(h, &m->face_count, sizeof m->face_count);
    if (m->face_count) h = fnv(h, m->face_size, sizeof *m->face_size * m->face_count);
    uint32_t loops = m->face_count ? m->face_start[m->face_count - 1] + m->face_size[m->face_count - 1] : 0;
    if (loops) h = fnv(h, m->loops, sizeof *m->loops * loops);
    if (m->vert_count) h = fnv(h, m->co, sizeof *m->co * m->vert_count);
    return h ? h : 1; // 0 means "none"
}

void history_node_free(HistNode* n) {
    free(n->sel);
    free(n->region);
    free(n->tv);
    free(n->td);
    memset(n, 0, sizeof *n);
}

static bool dup_array(void** dst, const void* src, size_t bytes) {
    *dst = NULL;
    if (!bytes) return true;
    *dst = malloc(bytes);
    if (!*dst) return false;
    memcpy(*dst, src, bytes);
    return true;
}

bool history_node_copy(HistNode* dst, const HistNode* src) {
    *dst = *src;
    dst->sel = NULL, dst->region = NULL, dst->tv = NULL, dst->td = NULL;
    bool ok = dup_array((void**)&dst->sel, src->sel, sizeof *src->sel * src->sel_count) &&
              dup_array((void**)&dst->region, src->region, sizeof *src->region * src->region_count) &&
              dup_array((void**)&dst->tv, src->tv, sizeof *src->tv * src->tcount) &&
              dup_array((void**)&dst->td, src->td, sizeof *src->td * src->tcount);
    if (!ok) history_node_free(dst);
    return ok;
}

static void mh_free(MeshHistory* h) {
    for (int i = 0; i < h->count; i++) history_node_free(&h->nodes[i]);
    free(h->nodes);
    memset(h, 0, sizeof *h);
}

static bool mh_copy(MeshHistory* dst, const MeshHistory* src) {
    *dst = *src;
    dst->nodes = NULL;
    dst->count = dst->cap = 0;
    if (!src->count) return true;
    dst->nodes = calloc((size_t)src->count, sizeof *dst->nodes);
    if (!dst->nodes) return false;
    dst->cap = src->count;
    for (int i = 0; i < src->count; i++) {
        if (!history_node_copy(&dst->nodes[i], &src->nodes[i])) {
            mh_free(dst);
            return false;
        }
        dst->count = i + 1;
    }
    return true;
}

void history_set_free(HistorySet* hs) {
    if (!hs) return;
    for (int i = 0; i < hs->count; i++) mh_free(&hs->items[i]);
    free(hs->items);
    free(hs);
}

HistorySet* history_set_copy(const HistorySet* hs) {
    if (!hs || !hs->count) return NULL;
    HistorySet* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->items = calloc((size_t)hs->count, sizeof *c->items);
    if (!c->items) {
        free(c);
        return NULL;
    }
    c->cap = hs->count;
    for (int i = 0; i < hs->count; i++) {
        if (!mh_copy(&c->items[i], &hs->items[i])) break;
        c->count = i + 1;
    }
    return c;
}

static bool mesh_slot_ok(const Scene* s, int mesh) { return mesh >= 0 && mesh < s->mesh_cap && s->meshes[mesh].used; }

const MeshHistory* history_of_c(const Scene* s, int mesh) {
    const HistorySet* hs = s->history;
    if (!hs || !mesh_slot_ok(s, mesh)) return NULL;
    for (int i = 0; i < hs->count; i++)
        if (hs->items[i].mesh == mesh) return &hs->items[i];
    return NULL;
}

MeshHistory* history_of(Scene* s, int mesh) { return (MeshHistory*)history_of_c(s, mesh); }

void history_remove(Scene* s, int mesh) {
    HistorySet* hs = s->history;
    if (!hs) return;
    for (int i = 0; i < hs->count; i++) {
        if (hs->items[i].mesh != mesh) continue;
        mh_free(&hs->items[i]);
        hs->items[i] = hs->items[--hs->count];
        i--;
    }
    if (!hs->count) {
        history_set_free(hs);
        s->history = NULL;
    }
}

void history_prune(Scene* s) {
    HistorySet* hs = s->history;
    if (!hs) return;
    for (int i = 0; i < hs->count; i++) {
        if (mesh_slot_ok(s, hs->items[i].mesh)) continue;
        mh_free(&hs->items[i]);
        hs->items[i] = hs->items[--hs->count];
        i--;
    }
    if (!hs->count) {
        history_set_free(hs);
        s->history = NULL;
    }
}

MeshHistory* history_start(Scene* s, int mesh, PrimitiveType type, const PrimParams* p) {
    if (!mesh_slot_ok(s, mesh)) return NULL;
    history_remove(s, mesh);
    if (!s->history) {
        s->history = calloc(1, sizeof *s->history);
        if (!s->history) return NULL;
    }
    HistorySet* hs = s->history;
    if (hs->count == hs->cap) {
        int cap = hs->cap ? hs->cap * 2 : 8;
        MeshHistory* ni = realloc(hs->items, sizeof *ni * (size_t)cap);
        if (!ni) return NULL;
        hs->items = ni;
        hs->cap = cap;
    }
    int number = 0;
    for (int i = 0; i < hs->count; i++)
        if (hs->items[i].prim_type == (int)type && hs->items[i].prim_number > number) number = hs->items[i].prim_number;
    MeshHistory* h = &hs->items[hs->count++];
    memset(h, 0, sizeof *h);
    h->mesh = mesh;
    h->prim_type = type;
    h->prim = *p;
    prim_params_clamp(type, &h->prim);
    h->prim_number = (uint16_t)(number + 1);
    h->out_key = history_mesh_key(&s->meshes[mesh]);
    return h;
}

// ---------------------------------------------------------------------------
// Running
// ---------------------------------------------------------------------------

bool history_op_recordable(int op) {
    return op > HSOP_NONE && op < HSOP_COUNT && op != HSOP_KNIFE && op != HSOP_RIP && op != HSOP_MULTICUT;
}

bool history_run_node(const HistNode* n, Mesh* m) {
    if (n->kind == HIST_TWEAK) {
        for (uint32_t k = 0; k < n->tcount; k++)
            if (n->tv[k] < m->vert_count) m->co[n->tv[k]] = v3_add(m->co[n->tv[k]], n->td[k]);
        mesh_rebuild(m);
        return true;
    }
    if (!history_op_recordable(n->call.op)) return false;
    HsCall call = n->call; // the positions the call names, taken again from this input
    bool r0 = n->ref_v[0] < m->vert_count, r1 = n->ref_v[1] < m->vert_count;
    if (call.op == HSOP_LOOPCUT && r0 && r1) call.p.loopcut.a = m->co[n->ref_v[0]], call.p.loopcut.b = m->co[n->ref_v[1]];
    if (call.op == HSOP_VERT_SLIDE && r0) call.p.vslide.target = m->co[n->ref_v[0]];
    memset(m->vsel, 0, sizeof *m->vsel * m->vert_count);
    for (uint32_t k = 0; k < n->sel_count; k++)
        if (n->sel[k] < m->vert_count) m->vsel[n->sel[k]] = true;
    uint8_t* fm = calloc(m->face_count + 1, 1);
    if (!fm) return false;
    for (uint32_t k = 0; k < n->region_count; k++)
        if (n->region[k] < m->face_count) fm[n->region[k]] = 1;
    MeshLocal L;
    memset(&L, 0, sizeof L);
    bool ok = mesh_local_begin(m, fm, &L); // the same calls as the live operator (app_hs.c region_begin + apply)
    free(fm);
    if (!ok) return false;
    uint32_t r = mesh_local_apply(m, &L, hs_exec, &call);
    mesh_local_free(&L);
    return r != 0;
}

bool history_run(const MeshHistory* h, int upto, Mesh* out, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    mesh_build_primitive_params(out, (PrimitiveType)h->prim_type, &h->prim);
    int n = upto < 0 || upto > h->count ? h->count : upto;
    for (int i = 0; i < n; i++) {
        const HistNode* node = &h->nodes[i];
        char name[48];
        history_node_name(h, i, name, sizeof name);
        if (out->vert_count != node->in_verts || out->face_count != node->in_faces) {
            if (err) snprintf(err, (size_t)err_cap, "%s: %u/%u", name, out->vert_count, node->in_verts);
            return false;
        }
        if (!history_run_node(node, out)) {
            if (err) snprintf(err, (size_t)err_cap, "%s", name);
            return false;
        }
    }
    return true;
}

static bool same_topology(const Mesh* a, const Mesh* b) {
    if (a->vert_count != b->vert_count || a->face_count != b->face_count) return false;
    if (a->face_count && memcmp(a->face_size, b->face_size, sizeof *a->face_size * a->face_count) != 0) return false;
    uint32_t la = a->face_count ? a->face_start[a->face_count - 1] + a->face_size[a->face_count - 1] : 0;
    return !la || memcmp(a->loops, b->loops, sizeof *a->loops * la) == 0;
}

static HistNode* push_node(MeshHistory* h) {
    if (h->count >= TL_HIST_MAX_NODES) return NULL;
    if (h->count == h->cap) {
        int cap = h->cap ? h->cap * 2 : 8;
        HistNode* nn = realloc(h->nodes, sizeof *nn * (size_t)cap);
        if (!nn) return NULL;
        h->nodes = nn;
        h->cap = cap;
    }
    HistNode* n = &h->nodes[h->count];
    memset(n, 0, sizeof *n);
    return n;
}

static const char* op_node_name(int op);

// Maya numbers the nodes per name: polyExtrudeFace1, polyExtrudeFace2 (an inset and an extrude share the name).
static uint16_t next_number(const MeshHistory* h, int kind, int op) {
    int number = 0;
    for (int i = 0; i < h->count; i++) {
        const HistNode* n = &h->nodes[i];
        bool same = n->kind == kind && (kind == HIST_TWEAK || strcmp(op_node_name(n->call.op), op_node_name(op)) == 0);
        if (same && n->number > number) number = n->number;
    }
    return (uint16_t)(number + 1);
}

HistSync history_sync(Scene* s, MeshHistory* h) {
    if (h->broken) return HSYNC_BROKEN;
    Mesh* live = &s->meshes[h->mesh];
    if (history_mesh_key(live) == h->out_key) return HSYNC_SAME;
    Mesh made;
    mesh_reset(&made);
    bool ok = history_run(h, -1, &made, NULL, 0) && history_mesh_key(&made) == h->out_key;
    HistSync r = HSYNC_BROKEN;
    if (ok && same_topology(&made, live)) {
        uint32_t moved = 0;
        for (uint32_t v = 0; v < live->vert_count; v++) moved += memcmp(&made.co[v], &live->co[v], sizeof(vec3)) != 0;
        HistNode* n = moved ? push_node(h) : NULL;
        if (!moved) {
            h->out_key = history_mesh_key(live);
            r = HSYNC_SAME;
        } else if (n) {
            n->kind = HIST_TWEAK;
            n->in_verts = live->vert_count;
            n->in_faces = live->face_count;
            n->tv = malloc(sizeof *n->tv * moved);
            n->td = malloc(sizeof *n->td * moved);
            if (n->tv && n->td) {
                for (uint32_t v = 0; v < live->vert_count; v++) {
                    if (memcmp(&made.co[v], &live->co[v], sizeof(vec3)) == 0) continue;
                    n->tv[n->tcount] = v;
                    n->td[n->tcount] = v3_sub(live->co[v], made.co[v]);
                    // the live vertex becomes exactly what the replay gives (at most a rounding away from where it
                    // was), so the mesh is always the output of its history bit for bit
                    live->co[v] = v3_add(made.co[v], n->td[n->tcount]);
                    n->tcount++;
                }
                mesh_rebuild(live);
                n->number = next_number(h, HIST_TWEAK, 0);
                h->count++;
                h->out_key = history_mesh_key(live);
                r = HSYNC_TWEAK;
            } else {
                free(n->tv);
                free(n->td);
                memset(n, 0, sizeof *n);
            }
        }
    }
    mesh_free(&made);
    if (r == HSYNC_BROKEN) h->broken = true;
    return r;
}

// The node of `call` on `input`: its selection and region (per face of input).
static bool make_op_node(HistNode* n, const HsCall* call, const Mesh* input, const uint8_t* region, int select_mode) {
    memset(n, 0, sizeof *n);
    n->kind = HIST_OP;
    n->select_mode = (uint8_t)select_mode;
    n->call = *call;
    n->in_verts = input->vert_count;
    n->in_faces = input->face_count;
    n->ref_v[0] = n->ref_v[1] = UINT32_MAX;
    if (call->op == HSOP_LOOPCUT) // the edge, as hs_exec finds it (by its ends' positions)
        for (uint32_t e = 0; e < input->edge_count && n->ref_v[0] == UINT32_MAX; e++) {
            vec3 p = input->co[input->edges[e][0]], q = input->co[input->edges[e][1]];
            vec3 a = call->p.loopcut.a, b = call->p.loopcut.b;
            if ((v3_len(v3_sub(p, a)) < 1e-6f && v3_len(v3_sub(q, b)) < 1e-6f) || (v3_len(v3_sub(p, b)) < 1e-6f && v3_len(v3_sub(q, a)) < 1e-6f)) {
                bool fwd = v3_len(v3_sub(p, a)) < 1e-6f;
                n->ref_v[0] = fwd ? input->edges[e][0] : input->edges[e][1];
                n->ref_v[1] = fwd ? input->edges[e][1] : input->edges[e][0];
            }
        }
    if (call->op == HSOP_VERT_SLIDE)
        for (uint32_t v = 0; v < input->vert_count && n->ref_v[0] == UINT32_MAX; v++)
            if (memcmp(&input->co[v], &call->p.vslide.target, sizeof(vec3)) == 0) n->ref_v[0] = v;
    for (uint32_t v = 0; v < input->vert_count; v++) n->sel_count += input->vsel[v] ? 1 : 0;
    for (uint32_t f = 0; f < input->face_count; f++) n->region_count += region[f] ? 1 : 0;
    n->sel = malloc(sizeof *n->sel * (n->sel_count + 1));
    n->region = malloc(sizeof *n->region * (n->region_count + 1));
    if (!n->sel || !n->region) {
        history_node_free(n);
        return false;
    }
    uint32_t k = 0;
    for (uint32_t v = 0; v < input->vert_count; v++)
        if (input->vsel[v]) n->sel[k++] = v;
    k = 0;
    for (uint32_t f = 0; f < input->face_count; f++)
        if (region[f]) n->region[k++] = f;
    return true;
}

// The node run alone on a copy of its input gives the live mesh, bit for bit.
static bool node_reproduces(const HistNode* n, const Mesh* input, const Mesh* live) {
    Mesh t;
    mesh_reset(&t);
    mesh_copy(&t, input);
    bool ok = history_run_node(n, &t) && history_mesh_key(&t) == history_mesh_key(live) && same_topology(&t, live);
    mesh_free(&t);
    return ok;
}

bool history_add_op(Scene* s, MeshHistory* h, const HsCall* call, const Mesh* input, const uint8_t* region, int select_mode) {
    if (h->broken) return false;
    Mesh* live = &s->meshes[h->mesh];
    HistNode* slot = push_node(h);
    HistNode n;
    if (!slot || !history_op_recordable(call->op) || !make_op_node(&n, call, input, region, select_mode)) {
        h->broken = true;
        return false;
    }
    if (!node_reproduces(&n, input, live)) {
        history_node_free(&n);
        h->broken = true;
        return false;
    }
    n.number = next_number(h, HIST_OP, call->op);
    *slot = n;
    h->count++;
    h->out_key = history_mesh_key(live);
    return true;
}

bool history_update_last(Scene* s, MeshHistory* h, const HsCall* call, const Mesh* input) {
    if (h->broken || !h->count || h->nodes[h->count - 1].kind != HIST_OP) return false;
    HistNode* last = &h->nodes[h->count - 1];
    HsCall was = last->call;
    last->call = *call;
    if (!node_reproduces(last, input, &s->meshes[h->mesh])) {
        last->call = was;
        h->broken = true;
        return false;
    }
    h->out_key = history_mesh_key(&s->meshes[h->mesh]);
    return true;
}

bool history_redo(Scene* s, MeshHistory* h, char* err, int err_cap) {
    if (err && err_cap) err[0] = '\0';
    Mesh* live = &s->meshes[h->mesh];
    if (h->broken) {
        if (err) snprintf(err, (size_t)err_cap, "broken");
        return false;
    }
    if ((live->sk && live->sk->count) || live->vgroup_count) {
        if (err) snprintf(err, (size_t)err_cap, "deform");
        return false;
    }
    if (history_sync(s, h) == HSYNC_BROKEN) { // what changed since the last time goes in first (a tweak), or stops here
        if (err) snprintf(err, (size_t)err_cap, "broken");
        return false;
    }
    Mesh out;
    mesh_reset(&out);
    if (!history_run(h, -1, &out, err, err_cap)) {
        mesh_free(&out);
        return false;
    }
    bool keep_mat = out.face_count == live->face_count && out.face_mat && live->face_mat;
    if (keep_mat) memcpy(out.face_mat, live->face_mat, sizeof *out.face_mat * out.face_count);
    if (out.vert_count == live->vert_count) memcpy(out.vsel, live->vsel, sizeof *out.vsel * out.vert_count);
    mesh_rebuild(&out);
    mesh_replace_geometry(live, &out);
    mesh_free(&out);
    h->out_key = history_mesh_key(live);
    return true;
}

bool history_delete_node(Scene* s, MeshHistory* h, int node, char* err, int err_cap) {
    if (node < 0 || node >= h->count) return false;
    HistNode gone = h->nodes[node];
    memmove(&h->nodes[node], &h->nodes[node + 1], sizeof *h->nodes * (size_t)(h->count - node - 1));
    h->count--;
    if (history_redo(s, h, err, err_cap)) {
        history_node_free(&gone);
        return true;
    }
    // put it back: nothing changed
    memmove(&h->nodes[node + 1], &h->nodes[node], sizeof *h->nodes * (size_t)(h->count - node));
    h->nodes[node] = gone;
    h->count++;
    return false;
}

// ---------------------------------------------------------------------------
// Names (Maya's)
// ---------------------------------------------------------------------------

static const char* op_node_name(int op) {
    switch (op) {
    case HSOP_BEVEL: return "polyBevel";
    case HSOP_INSET: return "polyExtrudeFace"; // Maya's inset is an extrude with offset
    case HSOP_LOOPCUT: return "polySplitRing";
    case HSOP_RING_CONNECT: return "polySplitRing";
    case HSOP_BRIDGE: return "polyBridgeEdge";
    case HSOP_FILL: return "polyCloseBorder";
    case HSOP_GRID_FILL: return "polyGridFill";
    case HSOP_DISSOLVE_VERTS:
    case HSOP_DISSOLVE_EDGES:
    case HSOP_DISSOLVE_FACES:
    case HSOP_DISSOLVE_LIMITED: return "polyDelEdge";
    case HSOP_CONNECT: return "polyConnectComponents";
    case HSOP_SPLIT: return "polyChipOff";
    case HSOP_DUPLICATE: return "polyDuplicateEdge";
    case HSOP_EXTRUDE_NORMALS:
    case HSOP_EXTRUDE_INDIV: return "polyExtrudeFace";
    case HSOP_SHRINK_FATTEN: return "polyMoveVertex";
    case HSOP_SPIN: return "polySpin";
    case HSOP_POKE: return "polyPoke";
    case HSOP_TRIANGULATE: return "polyTriangulate";
    case HSOP_TRIS_TO_QUADS: return "polyQuad";
    case HSOP_SUBDIVIDE: return "polySubdFace";
    case HSOP_CREASE: return "polyCrease";
    case HSOP_BISECT: return "polyCut";
    case HSOP_NORMALS: return "polyNormal";
    case HSOP_FLIP: return "polyNormal";
    case HSOP_OFFSET_LOOP: return "polyDuplicateEdge";
    case HSOP_SMOOTH: return "polyAverageVertex";
    default: return "polyModifier";
    }
}

static const char* prim_node_name(int type) {
    switch (type) {
    case PRIM_PLANE: return "polyPlane";
    case PRIM_CUBE: return "polyCube";
    case PRIM_UV_SPHERE: return "polySphere";
    case PRIM_ICO_SPHERE: return "polyPlatonicSolid";
    case PRIM_CYLINDER: return "polyCylinder";
    case PRIM_CONE: return "polyCone";
    case PRIM_TORUS: return "polyTorus";
    default: return "polyCube";
    }
}

void history_node_name(const MeshHistory* h, int node, char* out, int cap) {
    if (node < 0 || node >= h->count) {
        snprintf(out, (size_t)cap, "%s%u", prim_node_name(h->prim_type), h->prim_number);
        return;
    }
    const HistNode* n = &h->nodes[node];
    snprintf(out, (size_t)cap, "%s%u", n->kind == HIST_TWEAK ? "polyTweak" : op_node_name(n->call.op), n->number);
}

// Evaluating a geometry node tree (geonodes.h): the Geometry Nodes modifier's stage. The tree is evaluated from the
// Group Output backwards: a node runs only when something downstream asks for one of its outputs, once per evaluation.
// The values are geometries (geometry.h, shared by reference), single values and fields (M2c: functions evaluated per
// element of the geometry that asks for them, with the kernel's own math and noise functions). Each geometry node keeps
// its outputs between evaluations with a hash of everything they depend on: a change recomputes only what follows it.
#include "geonodes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kernel/kernel_types.h"
// The kernel's math and noise functions (C and GLSL) evaluate the fields; nothing of the shading data block is read
// here, but its helpers need these declared (as in hair_shade.c)
struct KernelGlobals {
    const float* f;
    const uint32_t* tex;
};
static inline float kfetch(const KernelGlobals* kg, int i) { return kg->f[i]; }
static inline kuint ktex_fetch(const KernelGlobals* kg, int i) { return kg->tex[i]; }
static inline KTriangle fetch_triangle(const KernelGlobals* kg, int prim) {
    KTriangle t;
    memset(&t, 0, sizeof t);
    (void)kg, (void)prim;
    return t;
}
#include "kernel/kernel_svm_tex.h"
#include "platform.h"

#include "geometry.h"
#include "geonodes_mesh.h"
#include "geowrangle.h"
#include "i18n.h"
#include "mesh.h"
#include "mod_mesh.h"
#include "mod_ops.h"
#include "modifier.h"
#include "modifier_eval.h"
#include "modifier_types.h"
#include "scene.h"
#include "sim.h"

// A socket's value during an evaluation: a geometry, a single value (an unlinked input, or a function of single values)
// or a field (a function evaluated per element of the geometry that asks for it: the node and output that make it).
typedef enum GeoValKind { GV_NONE = 0, GV_GEO, GV_VALUE, GV_FIELD } GeoValKind;
typedef struct GeoVal {
    uint8_t kind;
    Geometry* geo; // GV_GEO: one reference held by the evaluation
    float v[4];    // GV_VALUE: a float (v[0]), a vector (xyz) or a color
    int16_t node, sock; // GV_FIELD
} GeoVal;

// The per-node cache of a modifier (M2c, P2): the hash of everything a node's outputs depend on (its settings and,
// recursively, its inputs, down to the input geometry's content) and the geometries it gave for it.
typedef struct NodeCache {
    uint64_t hash[NT_MAX_NODES];
    Geometry* out[NT_MAX_NODES][NODE_MAX_OUT]; // owned meshes only (never the stack's input)
} NodeCache;

typedef struct EvalCtx {
    Scene* s;
    int object;
    const NodeTree* t;
    Geometry* input;   // the modifier's input (the Group Input's Geometry)
    uint64_t input_hash;
    NodeCache* cache;  // NULL: no cache (a bake, a one-off evaluation)
    GeoVal out[NT_MAX_NODES][NODE_MAX_OUT];
    uint8_t state[NT_MAX_NODES]; // 0 not run, 1 running (a cycle), 2 done
    uint8_t hstate[NT_MAX_NODES]; // node_hash: 0 not yet, 1 computing, 2 done
    uint64_t nhash[NT_MAX_NODES];
    int ran, reused;   // geometry nodes run / taken from the cache
    int zone_depth;    // > 0 inside a repeat or simulation zone's body: no per-node cache (the values change per pass)
    const char* mod_name; // the modifier (the simulation zones' state is kept by it)
    char err[160];
} EvalCtx;

static void fail(EvalCtx* c, const char* msg) {
    if (!c->err[0]) snprintf(c->err, sizeof c->err, "%s", msg);
}

static uint64_t mix64(uint64_t h, uint64_t v) {
    h ^= v + 0x9e3779b97f4a7c15ull + (h << 6) + (h >> 2);
    return h * 0xff51afd7ed558ccdull;
}
static uint64_t hash_bytes(uint64_t h, const void* data, size_t n) { // 8 bytes at a time (the input mesh can be large)
    const unsigned char* p = data;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        memcpy(&w, p + i, 8);
        h = (h ^ w) * 0x100000001b3ull;
        h ^= h >> 29;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 0x100000001b3ull;
    return h;
}

// The content of the modifier's input geometry (what the Group Input gives): positions, topology, attributes.
static uint64_t geometry_hash(const Geometry* g) {
    uint64_t h = 0x84222325cbf29ce4ull;
    const Mesh* m = g ? g->mesh : NULL;
    if (m) {
        h = hash_bytes(h, &m->vert_count, sizeof m->vert_count);
        h = hash_bytes(h, m->co, sizeof *m->co * m->vert_count);
        h = hash_bytes(h, m->face_size, sizeof *m->face_size * m->face_count);
        h = hash_bytes(h, m->loops, sizeof *m->loops * m->loop_count);
        if (m->loose_count) h = hash_bytes(h, m->loose, sizeof *m->loose * m->loose_count);
        if (m->uv && !m->no_uv) h = hash_bytes(h, m->uv, sizeof *m->uv * m->loop_count);
    }
    for (int c = 0; g && c < GEO_COMP_COUNT; c++)
        for (int i = 0; i < g->attrs[c].count; i++) {
            const GeoAttr* a = &g->attrs[c].items[i];
            h = hash_bytes(h, a->name, strlen(a->name));
            h = hash_bytes(h, &a->domain, 2);
            h = hash_bytes(h, a->data, (size_t)a->count * (size_t)geometry_attr_type_size(a->type));
        }
    return h;
}

// What a node's outputs depend on: its type, settings and unlinked values, and the hashes of what reaches its inputs.
static uint64_t node_hash(EvalCtx* c, int node) {
    if (node < 0 || node >= c->t->node_count) return 0;
    if (c->hstate[node] == 2) return c->nhash[node];
    if (c->hstate[node] == 1) return 0; // a cycle (eval_output reports it)
    c->hstate[node] = 1;
    const Node* n = &c->t->nodes[node];
    const NodeDef* d = node_def(n->type);
    uint64_t h = mix64(0x51ed270b7ab1cull, (uint64_t)n->type);
    h = mix64(h, (uint64_t)node); // the anonymous attributes it makes carry its index (M2d)
    if (n->type == GEO_NODE_SIM_OUTPUT) h = mix64(h, (uint64_t)(uint32_t)c->s->frame_current); // a simulation's state changes per frame
    h = hash_bytes(h, n->prop, sizeof n->prop);
    h = hash_bytes(h, n->value, sizeof n->value);
    h = hash_bytes(h, n->image, strlen(n->image));
    if (n->type == GEO_NODE_GROUP_INPUT) h = mix64(h, c->input_hash);
    for (int i = 0; d && i < d->nin; i++) {
        bool linked = false;
        for (int l = 0; l < c->t->link_count; l++) { // every link (a multi-input has several, in order)
            const NodeLink* k = &c->t->links[l];
            if (k->to != node || k->to_sock != i) continue;
            h = mix64(h, node_hash(c, k->from) * 31u + (uint64_t)k->from_sock);
            linked = true;
        }
        if (!linked) h = hash_bytes(h, n->in[i], sizeof n->in[i]);
    }
    c->hstate[node] = 2;
    c->nhash[node] = h;
    return h;
}

static GeoVal eval_output(EvalCtx* c, int node, int sock);

// The anonymous attribute a geometry node's field output reads (Blender's anonymous attributes; '.' hides it from the
// Spreadsheet and the object's mesh): made by the node on the geometry it gives, read on whichever geometry descends
// from it.
static void anon_name(char* out, size_t cap, int node, int sock) { snprintf(out, cap, ".gn%d_%d", node, sock); }

// Geometry nodes with field outputs (their values in anonymous attributes).
static bool has_anon_outputs(int type) {
    return type == GEO_NODE_DISTRIBUTE_POINTS || type == GEO_NODE_EXTRUDE_MESH || type == GEO_NODE_CAPTURE_ATTRIBUTE;
}

// The value reaching an input: its link's output, else the node's own value (an unlinked geometry input is empty; an
// unlinked implicit position is the position field).
static GeoVal eval_input(EvalCtx* c, int node, int sock) {
    int l = nodetree_input_link(c->t, node, sock);
    if (l >= 0) return eval_output(c, c->t->links[l].from, c->t->links[l].from_sock);
    const NodeDef* d = node_def(c->t->nodes[node].type);
    GeoVal v = { 0 };
    if (d && sock < d->nin && d->in[sock].kind != GEOF_GEOMETRY) {
        v.kind = GV_VALUE;
        memcpy(v.v, c->t->nodes[node].in[sock], sizeof v.v);
    }
    return v;
}

// A vector input as a vec3 (a geometry or a field reaching it: zero; the nodes that take fields read them as fields).
static vec3 input_vec(EvalCtx* c, int node, int sock) {
    GeoVal v = eval_input(c, node, sock);
    return v.kind == GV_VALUE ? v3(v.v[0], v.v[1], v.v[2]) : v3(0, 0, 0);
}

static void set_geo(EvalCtx* c, int node, int sock, Geometry* g) { // takes g's reference
    if (!g) {
        fail(c, TR("Memória insuficiente."));
        return;
    }
    c->out[node][sock].kind = GV_GEO;
    c->out[node][sock].geo = g;
}

// A changeable geometry from an input (a new reference: the value in the evaluation stays as it was).
static Geometry* input_geo_mutable(EvalCtx* c, int node, int sock) {
    GeoVal v = eval_input(c, node, sock);
    Geometry* g = v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new();
    return geometry_mutable(g);
}

// ======================================================================================================================
// Fields: evaluated per element of a component's domain, each node of the field once per context, over the thread pool
// ======================================================================================================================

#define FIELD_CHUNK 4096

typedef struct FieldCtx {
    EvalCtx* c;
    const Geometry* g; // NULL: a single value (no element to read)
    int comp, domain;
    uint32_t n;
    float* memo[NT_MAX_NODES][NODE_MAX_OUT]; // 4 floats per element
    float* temps[NT_MAX_NODES * 2];
    int ntemps;
    bool failed;
} FieldCtx;

static float* field_alloc(FieldCtx* f) {
    float* v = calloc((size_t)(f->n ? f->n : 1) * 4, sizeof(float));
    if (!v || f->ntemps >= (int)(sizeof f->temps / sizeof f->temps[0])) {
        free(v);
        f->failed = true;
        return NULL;
    }
    f->temps[f->ntemps++] = v;
    return v;
}

static void field_ctx_free(FieldCtx* f) {
    for (int i = 0; i < f->ntemps; i++) free(f->temps[i]);
    f->ntemps = 0;
}

static const float* field_get(FieldCtx* f, int node, int sock);

static const float* field_const(FieldCtx* f, const float v[4]) {
    float* a = field_alloc(f);
    for (uint32_t i = 0; a && i < f->n; i++) memcpy(a + (size_t)i * 4, v, sizeof(float) * 4);
    return a;
}

static const float* field_position(FieldCtx* f) {
    float* a = field_alloc(f);
    if (!a || !f->g) return a;
    vec3* p = malloc(sizeof *p * (f->n ? f->n : 1));
    if (p && geometry_attr_read(f->g, f->comp, "position", f->domain, GEO_ATTR_VEC3, p))
        for (uint32_t i = 0; i < f->n; i++) a[i * 4] = p[i].x, a[i * 4 + 1] = p[i].y, a[i * 4 + 2] = p[i].z;
    free(p);
    return a;
}

// What reaches an input as an array: a field's values, a single value repeated, or the implicit position.
static const float* field_input(FieldCtx* f, int node, int sock) {
    const NodeTree* t = f->c->t;
    int l = nodetree_input_link(t, node, sock);
    if (l >= 0) {
        GeoVal v = eval_output(f->c, t->links[l].from, t->links[l].from_sock);
        if (v.kind == GV_FIELD) return field_get(f, v.node, v.sock);
        float zero[4] = { 0, 0, 0, 0 };
        return field_const(f, v.kind == GV_VALUE ? v.v : zero);
    }
    const NodeDef* d = node_def(t->nodes[node].type);
    if (d && sock < d->nin && (d->in[sock].flags & (SOCKF_IMPLICIT_POSITION | SOCKF_IMPLICIT_GENERATED))) return field_position(f);
    return field_const(f, t->nodes[node].in[sock]);
}

static void mesh_normals(FieldCtx* f, float* out) {
    const Mesh* m = f->g->mesh;
    if (f->domain == GEO_DOMAIN_FACE) {
        for (uint32_t i = 0; i < m->face_count; i++) {
            vec3 nrm = mesh_face_normal(m, i);
            out[i * 4] = nrm.x, out[i * 4 + 1] = nrm.y, out[i * 4 + 2] = nrm.z;
        }
        return;
    }
    vec3* vn = mod_vertex_normals(m);
    if (!vn) {
        f->failed = true;
        return;
    }
    vec3* d = malloc(sizeof *d * (f->n ? f->n : 1));
    if (d && geometry_domain_adapt(f->g, GEO_COMP_MESH, GEO_DOMAIN_POINT, f->domain, GEO_ATTR_VEC3, vn, d))
        for (uint32_t i = 0; i < f->n; i++) {
            vec3 nrm = v3_norm(d[i]);
            out[i * 4] = nrm.x, out[i * 4 + 1] = nrm.y, out[i * 4 + 2] = nrm.z;
        }
    free(d);
    free(vn);
}

// The arithmetic nodes per element (the kernel's own functions: the same results as the shaders and the GPU).
typedef struct FieldJob {
    const Node* node;
    const float* in[9];
    float* out[3];
    uint32_t n;
} FieldJob;

static void field_job(void* arg, int chunk) {
    const FieldJob* j = arg;
    uint32_t a = (uint32_t)chunk * FIELD_CHUNK, b = a + FIELD_CHUNK < j->n ? a + FIELD_CHUNK : j->n;
    const Node* n = j->node;
    for (uint32_t i = a; i < b; i++) {
        const float* x[9];
        for (int k = 0; k < 9; k++) x[k] = j->in[k] ? j->in[k] + (size_t)i * 4 : NULL;
        float* o0 = j->out[0] + (size_t)i * 4;
        switch (n->type) {
        case NODE_VALUE: o0[0] = n->value[0]; break;
        case NODE_MATH: {
            float r = svm_math(n->prop[0], x[0][0], x[1][0], x[2][0]);
            o0[0] = n->prop[1] ? ksaturate(r) : r;
            break;
        }
        case NODE_VECTOR_MATH: {
            VMathResult r = svm_vector_math(n->prop[0], v3(x[0][0], x[0][1], x[0][2]), v3(x[1][0], x[1][1], x[1][2]),
                                            v3(x[2][0], x[2][1], x[2][2]), x[3][0]);
            o0[0] = r.v.x, o0[1] = r.v.y, o0[2] = r.v.z;
            j->out[1][(size_t)i * 4] = r.f;
            break;
        }
        case NODE_TEX_NOISE: {
            TexResult r = tex_noise(n->prop[0] + 1, n->prop[1], n->prop[2] != 0, v3(x[0][0], x[0][1], x[0][2]), x[1][0], x[2][0], x[3][0],
                                    x[4][0], x[5][0], x[6][0], x[7][0], x[8][0], true);
            o0[0] = r.fac;
            float* o1 = j->out[1] + (size_t)i * 4;
            o1[0] = r.color.x, o1[1] = r.color.y, o1[2] = r.color.z, o1[3] = 1.0f;
            break;
        }
        case NODE_COMBINE_XYZ: o0[0] = x[0][0], o0[1] = x[1][0], o0[2] = x[2][0]; break;
        case NODE_SEPARATE_XYZ:
            o0[0] = x[0][0];
            j->out[1][(size_t)i * 4] = x[0][1];
            j->out[2][(size_t)i * 4] = x[0][2];
            break;
        case GEO_NODE_SWITCH:
            if (n->prop[0] == 1) memcpy(j->out[1] + (size_t)i * 4, x[0][0] > 0.0f ? x[4] : x[3], sizeof(float) * 4);
            else o0[0] = x[0][0] > 0.0f ? x[2][0] : x[1][0];
            break;
        default: break;
        }
    }
}

static bool field_type(int type) {
    return type == NODE_VALUE || type == NODE_MATH || type == NODE_VECTOR_MATH || type == NODE_TEX_NOISE || type == NODE_COMBINE_XYZ ||
           type == NODE_SEPARATE_XYZ || type == GEO_NODE_POSITION || type == GEO_NODE_INDEX || type == GEO_NODE_NORMAL ||
           type == GEO_NODE_NAMED_ATTRIBUTE;
}
// A node evaluated as a function (per element or once): the field types and a Switch of numbers or vectors.
static bool is_field_node(const Node* n) { return field_type(n->type) || (n->type == GEO_NODE_SWITCH && n->prop[0] != 2); }
static int field_inputs(const Node* n, const NodeDef* d) { return n->type == GEO_NODE_SWITCH ? 5 : d->nin; } // not the Switch's geometries

// All of a field node's outputs computed in f, memoized; the one asked for returned.
static const float* field_get(FieldCtx* f, int node, int sock) {
    if (node < 0 || node >= f->c->t->node_count || sock < 0 || sock >= NODE_MAX_OUT) return NULL;
    if (f->memo[node][sock]) return f->memo[node][sock];
    const Node* n = &f->c->t->nodes[node];
    const NodeDef* d = node_def(n->type);
    if (d && has_anon_outputs(n->type)) { // a geometry node's field output: its anonymous attribute on this geometry
        float* a = field_alloc(f);
        char nm[32];
        anon_name(nm, sizeof nm, node, sock);
        if (a && f->g && !geometry_attr_read(f->g, f->comp, nm, f->domain, GEO_ATTR_COLOR, a)) memset(a, 0, sizeof(float) * 4 * f->n);
        f->memo[node][sock] = a;
        return a;
    }
    if (!d || !is_field_node(n)) {
        f->failed = true;
        return NULL;
    }
    float* outs[NODE_MAX_OUT] = { 0 };
    for (int k = 0; k < d->nout; k++)
        if (!(outs[k] = field_alloc(f))) return NULL;
    switch (n->type) {
    case GEO_NODE_POSITION: {
        const float* p = field_position(f);
        if (p) memcpy(outs[0], p, sizeof(float) * 4 * f->n);
        break;
    }
    case GEO_NODE_INDEX:
        for (uint32_t i = 0; i < f->n; i++) outs[0][i * 4] = (float)i;
        break;
    case GEO_NODE_NORMAL:
        if (f->g && f->comp == GEO_COMP_MESH && f->g->mesh) mesh_normals(f, outs[0]);
        else
            for (uint32_t i = 0; i < f->n; i++) outs[0][i * 4 + 2] = 1.0f; // no surface: +Z
        break;
    case GEO_NODE_NAMED_ATTRIBUTE: { // read on the asking domain; missing: zero and Exists false
        int type = n->prop[0] >= 0 && n->prop[0] < GEO_ATTR_TYPE_COUNT ? n->prop[0] : GEO_ATTR_FLOAT;
        bool vec = type == GEO_ATTR_VEC3 || type == GEO_ATTR_COLOR;
        float* tmp = f->g ? malloc(sizeof(float) * 4 * (f->n ? f->n : 1)) : NULL;
        bool ok = tmp && geometry_attr_read(f->g, f->comp, n->image, f->domain, vec ? GEO_ATTR_COLOR : GEO_ATTR_FLOAT, tmp);
        for (uint32_t i = 0; ok && i < f->n; i++) {
            if (vec) memcpy(outs[1] + (size_t)i * 4, tmp + (size_t)i * 4, sizeof(float) * 4);
            else outs[0][i * 4] = type == GEO_ATTR_INT ? truncf(tmp[i]) : type == GEO_ATTR_BOOL ? (tmp[i] > 0.0f ? 1.0f : 0.0f) : tmp[i];
            outs[2][i * 4] = 1.0f;
        }
        free(tmp);
        break;
    }
    default: { // the arithmetic: inputs as arrays, then the elements in chunks over the thread pool
        FieldJob j;
        memset(&j, 0, sizeof j);
        j.node = n;
        j.n = f->n;
        for (int k = 0; k < field_inputs(n, d) && k < 9; k++)
            if (!(j.in[k] = field_input(f, node, k))) return NULL;
        for (int k = 0; k < 3 && k < d->nout; k++) j.out[k] = outs[k];
        int chunks = (int)((f->n + FIELD_CHUNK - 1) / FIELD_CHUNK);
        if (chunks > 1) tl_parallel_for(chunks, field_job, &j);
        else if (chunks == 1) field_job(&j, 0);
        break;
    }
    }
    for (int k = 0; k < d->nout; k++) f->memo[node][k] = outs[k];
    return f->memo[node][sock];
}

// A field node run as part of the tree: a field when one of its inputs is (or it reads the geometry), else its single
// value computed now.
static void run_field_node(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    const NodeDef* d = node_def(n->type);
    bool field = n->type == GEO_NODE_POSITION || n->type == GEO_NODE_INDEX || n->type == GEO_NODE_NORMAL || n->type == GEO_NODE_NAMED_ATTRIBUTE;
    for (int k = 0; d && k < field_inputs(n, d) && !field; k++) {
        if (d->in[k].flags & (SOCKF_IMPLICIT_POSITION | SOCKF_IMPLICIT_GENERATED)) {
            field = nodetree_input_link(c->t, node, k) < 0; // an unlinked implicit position (Noise's Vector)
            if (field) break;
        }
        GeoVal v = eval_input(c, node, k);
        if (v.kind == GV_GEO) {
            fail(c, TR("Uma geometria não pode entrar num campo."));
            return;
        }
        field = v.kind == GV_FIELD;
    }
    if (field) {
        for (int k = 0; d && k < d->nout; k++) {
            c->out[node][k].kind = GV_FIELD;
            c->out[node][k].node = (int16_t)node;
            c->out[node][k].sock = (int16_t)k;
        }
        return;
    }
    FieldCtx* f = calloc(1, sizeof *f); // single values: one element, no geometry
    if (!f) {
        fail(c, TR("Memória insuficiente."));
        return;
    }
    f->c = c;
    f->n = 1;
    for (int k = 0; d && k < d->nout; k++) {
        const float* v = field_get(f, node, k);
        c->out[node][k].kind = GV_VALUE;
        if (v) memcpy(c->out[node][k].v, v, sizeof(float) * 4);
    }
    if (f->failed) fail(c, TR("Memória insuficiente."));
    field_ctx_free(f);
    free(f);
}

// A field input of a geometry node evaluated on a component's domain (n values, 4 floats each, the caller frees it).
static float* eval_field_on(EvalCtx* c, int node, int sock, const Geometry* g, int comp, int domain) {
    FieldCtx* f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->c = c;
    f->g = g;
    f->comp = comp;
    f->domain = domain;
    f->n = geometry_domain_size(g, comp, domain);
    const float* v = field_input(f, node, sock);
    float* out = v && !f->failed ? malloc(sizeof(float) * 4 * (f->n ? f->n : 1)) : NULL;
    if (out) memcpy(out, v, sizeof(float) * 4 * f->n);
    field_ctx_free(f);
    free(f);
    if (!out) fail(c, TR("Memória insuficiente."));
    return out;
}

// ======================================================================================================================
// The geometry nodes
// ======================================================================================================================

// The point-like domain of each component Set Position moves (instances: their origins).
static const int MOVED[][2] = { { GEO_COMP_MESH, GEO_DOMAIN_POINT }, { GEO_COMP_CURVES, GEO_DOMAIN_POINT }, { GEO_COMP_POINTS, GEO_DOMAIN_POINT },
                                { GEO_COMP_INSTANCES, GEO_DOMAIN_INSTANCE } };

static void set_position(EvalCtx* c, int node) {
    GeoVal in = eval_input(c, node, 0);
    if (in.kind != GV_GEO || !in.geo) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    Geometry* g = input_geo_mutable(c, node, 0);
    for (int k = 0; g && k < 4 && !c->err[0]; k++) {
        int comp = MOVED[k][0], dom = MOVED[k][1];
        uint32_t n = geometry_domain_size(g, comp, dom);
        if (!geometry_has(g, comp) || !n) continue;
        float* sel = eval_field_on(c, node, 1, g, comp, dom);
        float* pos = eval_field_on(c, node, 2, g, comp, dom);
        float* off = eval_field_on(c, node, 3, g, comp, dom);
        if (sel && pos && off) {
            vec3* co = comp == GEO_COMP_MESH ? (geometry_mesh_for_write(g) ? g->mesh->co : NULL) : comp == GEO_COMP_CURVES ? g->curves->co
                       : comp == GEO_COMP_POINTS ? g->points->co : NULL;
            for (uint32_t i = 0; i < n; i++) {
                if (!(sel[i * 4] > 0.0f)) continue;
                vec3 p = v3(pos[i * 4] + off[i * 4], pos[i * 4 + 1] + off[i * 4 + 1], pos[i * 4 + 2] + off[i * 4 + 2]);
                if (co) co[i] = p;
                else if (comp == GEO_COMP_INSTANCES) g->inst->xform[i].m[12] = p.x, g->inst->xform[i].m[13] = p.y, g->inst->xform[i].m[14] = p.z;
            }
            if (comp == GEO_COMP_MESH && g->mesh) mesh_update_positions(g->mesh);
        }
        free(sel), free(pos), free(off);
    }
    set_geo(c, node, 0, g);
}

static void store_attribute(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    GeoVal in = eval_input(c, node, 0);
    if (in.kind != GV_GEO || !in.geo) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    int type = n->prop[0] >= 0 && n->prop[0] < GEO_ATTR_TYPE_COUNT ? n->prop[0] : GEO_ATTR_FLOAT;
    int dom = n->prop[1] >= 0 && n->prop[1] < GEO_DOMAIN_COUNT ? n->prop[1] : GEO_DOMAIN_POINT;
    bool vec = type == GEO_ATTR_VEC3 || type == GEO_ATTR_COLOR;
    if (!n->image[0] || strcmp(n->image, "position") == 0) { // nothing to store (Blender: the geometry passes)
        set_geo(c, node, 0, geometry_ref(in.geo));
        return;
    }
    Geometry* g = input_geo_mutable(c, node, 0);
    for (int comp = 0; g && comp < GEO_COMP_VOLUME && !c->err[0]; comp++) {
        if (!geometry_has(g, comp) || !geometry_comp_has_domain(comp, dom)) continue;
        uint32_t cnt = geometry_domain_size(g, comp, dom);
        float* sel = eval_field_on(c, node, 1, g, comp, dom);
        float* val = eval_field_on(c, node, vec ? 3 : 2, g, comp, dom);
        // the old values stay where the selection is off (read before the attribute is made again)
        void* old = malloc((size_t)(cnt ? cnt : 1) * (size_t)geometry_attr_type_size(type));
        bool had = old && geometry_attr_read(g, comp, n->image, dom, type, old);
        void* dst = sel && val ? geometry_attr_ensure(g, comp, n->image, dom, type) : NULL;
        for (uint32_t i = 0; dst && i < cnt; i++) {
            if (!(sel[i * 4] > 0.0f)) {
                if (had) memcpy((char*)dst + (size_t)i * geometry_attr_type_size(type), (char*)old + (size_t)i * geometry_attr_type_size(type),
                                (size_t)geometry_attr_type_size(type));
                continue;
            }
            const float* v = val + (size_t)i * 4;
            switch (type) {
            case GEO_ATTR_FLOAT: ((float*)dst)[i] = v[0]; break;
            case GEO_ATTR_INT: ((int32_t*)dst)[i] = (int32_t)v[0]; break;
            case GEO_ATTR_BOOL: ((uint8_t*)dst)[i] = v[0] > 0.0f; break;
            case GEO_ATTR_VEC3: ((vec3*)dst)[i] = v3(v[0], v[1], v[2]); break;
            default: memcpy((float*)dst + (size_t)i * 4, v, sizeof(float) * 4); break;
            }
        }
        free(old), free(sel), free(val);
    }
    set_geo(c, node, 0, g);
}

// --- P2: the Wrangle (an expression per element, geowrangle.h) --------------------------------------------------

typedef struct WrWidth {
    const Geometry* g;
    int comp;
} WrWidth;

static int wr_width(void* user, const char* name) {
    const WrWidth* w = user;
    if (strcmp(name, "P") == 0 || strcmp(name, "N") == 0) return 3;
    const GeoAttr* a = geometry_attr_find(w->g, w->comp, name);
    if (!a) return 0;
    return a->type == GEO_ATTR_VEC3 || a->type == GEO_ATTR_COLOR ? 3 : 1;
}

// The values of a slot before the program runs (4 floats per element): P, N, an input (A, B, V) or an attribute.
static float* wr_slot_values(EvalCtx* c, int node, const WrangleSlot* sl, Geometry* g, int comp, int dom, uint32_t n) {
    if (sl->name[0] == '#') return eval_field_on(c, node, sl->name[1] == 'A' ? 2 : sl->name[1] == 'B' ? 3 : 4, g, comp, dom);
    float* a = calloc((size_t)(n ? n : 1) * 4, sizeof(float));
    if (!a || !sl->exists) return a;
    if (strcmp(sl->name, "N") == 0) {
        FieldCtx* f = calloc(1, sizeof *f);
        if (f) {
            f->c = c, f->g = g, f->comp = comp, f->domain = dom, f->n = n;
            if (comp == GEO_COMP_MESH && g->mesh) mesh_normals(f, a);
            else
                for (uint32_t i = 0; i < n; i++) a[i * 4 + 2] = 1.0f;
        }
        free(f);
        return a;
    }
    bool vec = sl->width == 3;
    float* tmp = malloc(sizeof(float) * (vec ? 4 : 1) * (n ? n : 1));
    const char* name = strcmp(sl->name, "P") == 0 ? "position" : sl->name;
    bool ok = tmp && (strcmp(name, "position") == 0 ? geometry_attr_read(g, comp, name, dom, GEO_ATTR_VEC3, tmp)
                                                      : geometry_attr_read(g, comp, name, dom, vec ? GEO_ATTR_COLOR : GEO_ATTR_FLOAT, tmp));
    for (uint32_t i = 0; ok && i < n; i++) {
        if (strcmp(name, "position") == 0) memcpy(a + (size_t)i * 4, tmp + (size_t)i * 3, sizeof(float) * 3);
        else if (vec) memcpy(a + (size_t)i * 4, tmp + (size_t)i * 4, sizeof(float) * 4);
        else a[i * 4] = tmp[i];
    }
    free(tmp);
    return a;
}

// A written slot back into the geometry: P moves the points (or the instances' origins), an attribute keeps its type
// when it fits the value (a number into Float / Integer / Boolean, a vector into Vector / Color), else becomes Float or
// Vector on the node's domain.
static void wr_store(Geometry* g, int comp, int dom, const WrangleSlot* sl, const float* v, uint32_t n) {
    if (strcmp(sl->name, "P") == 0) {
        vec3* co = comp == GEO_COMP_MESH ? (geometry_mesh_for_write(g) ? g->mesh->co : NULL) : comp == GEO_COMP_CURVES ? g->curves->co
                   : comp == GEO_COMP_POINTS ? g->points->co : NULL;
        for (uint32_t i = 0; i < n; i++) {
            if (co) co[i] = v3(v[i * 4], v[i * 4 + 1], v[i * 4 + 2]);
            else if (comp == GEO_COMP_INSTANCES) g->inst->xform[i].m[12] = v[i * 4], g->inst->xform[i].m[13] = v[i * 4 + 1], g->inst->xform[i].m[14] = v[i * 4 + 2];
        }
        if (comp == GEO_COMP_MESH && g->mesh) mesh_update_positions(g->mesh);
        return;
    }
    const GeoAttr* old = geometry_attr_find(g, comp, sl->name);
    int type = sl->width == 3 ? GEO_ATTR_VEC3 : GEO_ATTR_FLOAT;
    if (old && (sl->width == 3) == (old->type == GEO_ATTR_VEC3 || old->type == GEO_ATTR_COLOR)) type = old->type;
    void* dst = geometry_attr_ensure(g, comp, sl->name, dom, type);
    for (uint32_t i = 0; dst && i < n; i++) {
        const float* x = v + (size_t)i * 4;
        switch (type) {
        case GEO_ATTR_FLOAT: ((float*)dst)[i] = x[0]; break;
        case GEO_ATTR_INT: ((int32_t*)dst)[i] = (int32_t)x[0]; break;
        case GEO_ATTR_BOOL: ((uint8_t*)dst)[i] = x[0] > 0.0f; break;
        case GEO_ATTR_VEC3: ((vec3*)dst)[i] = v3(x[0], x[1], x[2]); break;
        default: memcpy((float*)dst + (size_t)i * 4, x, sizeof(float) * 4); break;
        }
    }
}

static void wrangle(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    GeoVal in = eval_input(c, node, 0);
    if (in.kind != GV_GEO || !in.geo) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    if (!n->image[0]) { // no expression: the geometry passes
        set_geo(c, node, 0, geometry_ref(in.geo));
        return;
    }
    int dom = n->prop[0] >= 0 && n->prop[0] < GEO_DOMAIN_COUNT ? n->prop[0] : GEO_DOMAIN_POINT;
    Geometry* g = input_geo_mutable(c, node, 0);
    for (int comp = 0; g && comp < GEO_COMP_VOLUME && !c->err[0]; comp++) {
        uint32_t cnt = geometry_has(g, comp) && geometry_comp_has_domain(comp, dom) ? geometry_domain_size(g, comp, dom) : 0;
        if (!cnt) continue;
        WrWidth ww = { g, comp };
        char e[160];
        WrangleProg* p = wrangle_compile(n->image, wr_width, &ww, e, sizeof e);
        if (!p) {
            fail(c, e);
            break;
        }
        int ns = wrangle_slot_count(p);
        bool p_ok = dom == GEO_DOMAIN_POINT || dom == GEO_DOMAIN_INSTANCE;
        for (int k = 0; k < ns; k++)
            if (wrangle_slot(p, k)->write && strcmp(wrangle_slot(p, k)->name, "P") == 0 && !p_ok)
                fail(c, TR("O Wrangle só escreve @P no domínio Ponto (ou Instância)."));
        float* data[WRANGLE_MAX_SLOTS] = { 0 };
        bool ok = !c->err[0];
        for (int k = 0; k < ns && ok; k++) ok = (data[k] = wr_slot_values(c, node, wrangle_slot(p, k), g, comp, dom, cnt)) != NULL;
        float* sel = ok ? eval_field_on(c, node, 1, g, comp, dom) : NULL;
        if (ok && sel && wrangle_run(p, data, sel, cnt)) {
            for (int k = 0; k < ns; k++)
                if (wrangle_slot(p, k)->write) wr_store(g, comp, dom, wrangle_slot(p, k), data[k], cnt);
        } else if (!c->err[0]) {
            fail(c, TR("Memória insuficiente."));
        }
        for (int k = 0; k < ns; k++) free(data[k]);
        free(sel);
        wrangle_free(p);
    }
    set_geo(c, node, 0, g);
}

// --- M2d: the initial set of nodes ------------------------------------------------------------------------------

static Geometry* owned(Geometry* g); // below: a geometry with meshes of its own (the simulation's frames keep them)

// A single value input (a field there is a problem: these nodes take one value).
static float input_float(EvalCtx* c, int node, int sock) {
    GeoVal v = eval_input(c, node, sock);
    if (v.kind == GV_FIELD) fail(c, TR("Esta entrada precisa de um valor único, não de um campo."));
    return v.kind == GV_VALUE ? v.v[0] : 0.0f;
}
static int input_int(EvalCtx* c, int node, int sock, int lo, int hi) {
    float f = input_float(c, node, sock);
    int i = (int)lroundf(f);
    return i < lo ? lo : i > hi ? hi : i;
}
static Geometry* input_geometry(EvalCtx* c, int node, int sock) { // borrowed from the evaluation, NULL none
    GeoVal v = eval_input(c, node, sock);
    return v.kind == GV_GEO ? v.geo : NULL;
}
static Geometry* with_mesh(Mesh* m) { // a new geometry holding m (taken over)
    if (!m) return NULL;
    Geometry* g = geometry_new();
    if (!g) {
        mesh_free(m);
        free(m);
        return NULL;
    }
    geometry_set_mesh(g, m);
    return g;
}

// The mesh component replaced by r, its point and face attributes carried by the sources (vsrc: the input vertex of
// each new vertex, fsrc: the input face of each new face; UINT32_MAX or NULL: zero); the others are dropped.
static void replace_mesh(Geometry* g, Mesh* r, const uint32_t* vsrc, const uint32_t* fsrc) {
    GeoAttrs* at = &g->attrs[GEO_COMP_MESH];
    int n = at->count;
    GeoAttr* keep = n ? calloc((size_t)n, sizeof *keep) : NULL;
    int nk = 0;
    for (int i = 0; keep && i < n; i++) {
        const GeoAttr* a = &at->items[i];
        if (!((a->domain == GEO_DOMAIN_POINT && vsrc) || (a->domain == GEO_DOMAIN_FACE && fsrc))) continue;
        size_t bytes = (size_t)a->count * (size_t)geometry_attr_type_size(a->type);
        keep[nk] = *a;
        keep[nk].data = malloc(bytes ? bytes : 1);
        if (!keep[nk].data) continue;
        memcpy(keep[nk].data, a->data, bytes);
        nk++;
    }
    geometry_set_mesh(g, r);
    for (int i = 0; i < nk; i++) {
        const GeoAttr* a = &keep[i];
        const uint32_t* src = a->domain == GEO_DOMAIN_POINT ? vsrc : fsrc;
        uint32_t cnt = geometry_domain_size(g, GEO_COMP_MESH, a->domain);
        int sz = geometry_attr_type_size(a->type);
        char* dst = geometry_attr_ensure(g, GEO_COMP_MESH, a->name, a->domain, a->type);
        for (uint32_t e = 0; dst && e < cnt; e++) {
            if (src[e] < a->count) memcpy(dst + (size_t)e * sz, (const char*)a->data + (size_t)src[e] * sz, (size_t)sz);
            else memset(dst + (size_t)e * sz, 0, (size_t)sz);
        }
        free(keep[i].data);
    }
    free(keep);
}

// An anonymous attribute of the node's field output (4 floats per element in v, or one float per element in f).
static void store_anon(Geometry* g, int comp, int domain, int node, int sock, int type, const float* v4, const uint8_t* flags) {
    char nm[32];
    anon_name(nm, sizeof nm, node, sock);
    void* dst = geometry_attr_ensure(g, comp, nm, domain, type);
    uint32_t n = geometry_domain_size(g, comp, domain);
    for (uint32_t i = 0; dst && i < n; i++) {
        if (type == GEO_ATTR_VEC3) ((vec3*)dst)[i] = v3(v4[i * 4], v4[i * 4 + 1], v4[i * 4 + 2]);
        else ((float*)dst)[i] = flags ? (float)flags[i] : v4[i * 4];
    }
}

static void primitive(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    Geometry* g = NULL;
    switch (n->type) {
    case GEO_NODE_MESH_GRID:
        g = with_mesh(gnm_grid(input_float(c, node, 0), input_float(c, node, 1), input_int(c, node, 2, 1, 10000), input_int(c, node, 3, 1, 10000)));
        break;
    case GEO_NODE_MESH_CUBE:
        g = with_mesh(gnm_cube(input_vec(c, node, 0), input_int(c, node, 1, 2, 1000), input_int(c, node, 2, 2, 1000), input_int(c, node, 3, 2, 1000)));
        break;
    case GEO_NODE_MESH_UV_SPHERE:
        g = with_mesh(gnm_uv_sphere(input_int(c, node, 0, 3, 1024), input_int(c, node, 1, 2, 1024), input_float(c, node, 2)));
        break;
    case GEO_NODE_MESH_ICO_SPHERE: g = with_mesh(gnm_ico_sphere(input_float(c, node, 0), input_int(c, node, 1, 1, 7))); break;
    case GEO_NODE_MESH_CYLINDER: {
        float r = input_float(c, node, 2);
        float depth = input_float(c, node, 3);
        g = with_mesh(gnm_cone(input_int(c, node, 0, 3, 4096), input_int(c, node, 1, 1, 1024), r, r, depth, n->prop[0], -depth * 0.5f));
        break;
    }
    case GEO_NODE_MESH_CONE:
        g = with_mesh(gnm_cone(input_int(c, node, 0, 3, 4096), input_int(c, node, 1, 1, 1024), input_float(c, node, 2), input_float(c, node, 3),
                               input_float(c, node, 4), n->prop[0], 0.0f)); // Blender's Cone stands on z = 0
        break;
    case GEO_NODE_MESH_LINE: g = with_mesh(gnm_line(input_int(c, node, 0, 0, 10000000), input_vec(c, node, 1), input_vec(c, node, 2))); break;
    case GEO_NODE_MESH_CIRCLE: g = with_mesh(gnm_circle(input_int(c, node, 0, 3, 1000000), input_float(c, node, 1), n->prop[0])); break;
    case GEO_NODE_CURVE_LINE:
        g = geometry_new();
        if (g && !gnc_line(g, input_vec(c, node, 0), input_vec(c, node, 1))) geometry_unref(g), g = NULL;
        break;
    case GEO_NODE_CURVE_CIRCLE:
        g = geometry_new();
        if (g && !gnc_circle(g, input_int(c, node, 0, 3, 1000000), input_float(c, node, 1))) geometry_unref(g), g = NULL;
        break;
    default: break;
    }
    set_geo(c, node, 0, g);
}

static void node_curve_to_mesh(EvalCtx* c, int node) {
    Geometry* cg = input_geometry(c, node, 0);
    Geometry* pg = input_geometry(c, node, 1);
    if (!cg || !cg->curves || !cg->curves->point_count) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    uint32_t np = cg->curves->point_count;
    float* sc4 = eval_field_on(c, node, 2, cg, GEO_COMP_CURVES, GEO_DOMAIN_POINT);
    float* sc = sc4 ? malloc(sizeof *sc * np) : NULL;
    for (uint32_t i = 0; sc && i < np; i++) sc[i] = sc4[i * 4];
    bool caps = c->t->nodes[node].in[3][0] > 0.5f;
    Mesh* m = sc ? gnm_curve_to_mesh(cg->curves, pg ? pg->curves : NULL, sc, caps) : NULL;
    free(sc4), free(sc);
    set_geo(c, node, 0, with_mesh(m));
}

// The mesh normals on a domain (4 floats per element; the caller frees).
static float* mesh_normals_on(EvalCtx* c, Geometry* g, int domain) {
    uint32_t n = geometry_domain_size(g, GEO_COMP_MESH, domain);
    float* a = calloc((size_t)(n ? n : 1) * 4, sizeof(float));
    FieldCtx* f = calloc(1, sizeof *f);
    if (a && f) {
        f->c = c, f->g = g, f->comp = GEO_COMP_MESH, f->domain = domain, f->n = n;
        mesh_normals(f, a);
    }
    free(f);
    return a;
}

static void extrude_mesh(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    GeoVal in = eval_input(c, node, 0);
    if (in.kind != GV_GEO || !in.geo) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    if (!in.geo->mesh) {
        set_geo(c, node, 0, geometry_ref(in.geo));
        return;
    }
    int mode = n->prop[0] >= 0 && n->prop[0] <= 2 ? n->prop[0] : 2;
    int dom = mode == 0 ? GEO_DOMAIN_POINT : mode == 1 ? GEO_DOMAIN_EDGE : GEO_DOMAIN_FACE, odom = mode == 2 ? GEO_DOMAIN_FACE : GEO_DOMAIN_POINT;
    Geometry* g = input_geo_mutable(c, node, 0);
    if (!g) {
        set_geo(c, node, 0, NULL);
        return;
    }
    float* sel = eval_field_on(c, node, 1, g, GEO_COMP_MESH, dom);
    float* off = nodetree_input_link(c->t, node, 2) >= 0 ? eval_field_on(c, node, 2, g, GEO_COMP_MESH, odom) : mesh_normals_on(c, g, odom);
    float* scl = eval_field_on(c, node, 3, g, GEO_COMP_MESH, odom);
    uint32_t no = geometry_domain_size(g, GEO_COMP_MESH, odom);
    for (uint32_t i = 0; off && scl && i < no; i++)
        for (int k = 0; k < 3; k++) off[i * 4 + k] *= scl[i * 4];
    uint8_t *top = NULL, *side = NULL;
    uint32_t *vsrc = NULL, *fsrc = NULL;
    Mesh* r = sel && off && scl ? gnm_extrude(g->mesh, mode, sel, off, n->in[4][0] > 0.5f, &top, &side, &vsrc, &fsrc) : NULL;
    if (r) {
        replace_mesh(g, r, vsrc, fsrc);
        if (mode == 2) { // Top and Side: the faces' anonymous attributes
            store_anon(g, GEO_COMP_MESH, GEO_DOMAIN_FACE, node, 1, GEO_ATTR_FLOAT, NULL, top);
            store_anon(g, GEO_COMP_MESH, GEO_DOMAIN_FACE, node, 2, GEO_ATTR_FLOAT, NULL, side);
        }
    } else if (!c->err[0]) {
        fail(c, TR("Memória insuficiente."));
    }
    free(sel), free(off), free(scl), free(top), free(side), free(vsrc), free(fsrc);
    set_geo(c, node, 0, g);
}

static void subdivide(EvalCtx* c, int node, bool simple) {
    GeoVal in = eval_input(c, node, 0);
    int level = input_int(c, node, 1, 0, 6);
    if (in.kind != GV_GEO || !in.geo) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    if (!in.geo->mesh || !in.geo->mesh->face_count || level == 0) {
        set_geo(c, node, 0, geometry_ref(in.geo));
        return;
    }
    Geometry* g = input_geo_mutable(c, node, 0);
    Mesh* out = gnm_new();
    SubsurfSettings ss;
    memset(&ss, 0, sizeof ss);
    ss.levels = ss.render_levels = level;
    ss.quality = 3;
    ss.uv_smooth = SUBSURF_UV_KEEP_BOUNDARIES;
    ss.boundary = SUBSURF_BOUNDARY_ALL;
    ss.creases = true;
    ss.limit_surface = true; // the node's default (Limit Surface on)
    ss.simple = simple;
    if (g && out && mod_subsurf(g->mesh, out, &ss, level, false)) {
        replace_mesh(g, out, NULL, NULL); // the attributes are not carried through the subdivision (yet)
    } else {
        if (out) mesh_free(out), free(out);
        if (!g) fail(c, TR("Memória insuficiente."));
    }
    set_geo(c, node, 0, g);
}

static Mesh* geometry_as_mesh(const Geometry* g) { // everything realized into one new mesh, NULL without memory
    Mesh* m = gnm_new();
    if (m && g && !geometry_to_mesh(g, m)) {
        mesh_free(m);
        free(m);
        return NULL;
    }
    return m;
}

static void mesh_boolean(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    Geometry* a = input_geometry(c, node, 0);
    Geometry* parts[NT_MAX_LINKS];
    int np = 0;
    for (int l = 0; l < c->t->link_count; l++) {
        const NodeLink* k = &c->t->links[l];
        if (k->to != node || k->to_sock != 1) continue;
        GeoVal v = eval_output(c, k->from, k->from_sock);
        if (v.kind == GV_GEO && v.geo) parts[np++] = v.geo;
    }
    int op = n->prop[0] >= 0 && n->prop[0] <= 2 ? n->prop[0] : BOOL_DIFFERENCE;
    Geometry* bj = np ? geometry_join(parts, np) : NULL;
    Mesh* ma = a ? geometry_as_mesh(a) : NULL;
    Mesh* mb = bj ? geometry_as_mesh(bj) : NULL;
    geometry_unref(bj);
    Mesh* out = gnm_new();
    if (!out || (a && !ma) || (bj && !mb)) {
        fail(c, TR("Memória insuficiente."));
    } else if (!ma || !ma->face_count || !mb || !mb->face_count) { // one side empty: Union / Difference give the other, Intersect nothing
        if (op != BOOL_INTERSECT) {
            const Mesh* keep = ma && ma->face_count ? ma : op == BOOL_UNION ? mb : NULL;
            if (keep) mesh_copy(out, keep);
        }
        mesh_rebuild(out);
    } else {
        BooleanSettings bs;
        memset(&bs, 0, sizeof bs);
        bs.op = (uint8_t)op;
        bs.solver = BOOL_EXACT;
        bs.double_threshold = 1e-6f;
        bs.object = -1;
        if (!mod_boolean(ma, out, &bs, mb, mat4_identity(), false)) { // nothing changed: the first mesh
            mesh_free(out);
            mesh_reset(out);
            mesh_copy(out, ma);
            mesh_rebuild(out);
        }
    }
    if (ma) mesh_free(ma), free(ma);
    if (mb) mesh_free(mb), free(mb);
    set_geo(c, node, 0, out ? with_mesh(out) : NULL);
}

static void instance_on_points(EvalCtx* c, int node) {
    Geometry* pg = input_geometry(c, node, 0);
    Geometry* ig = input_geometry(c, node, 2);
    Geometry* out = geometry_new();
    GeoInstances* inst = out ? geometry_instances_ensure(out) : NULL;
    if (!inst) {
        geometry_unref(out);
        set_geo(c, node, 0, NULL);
        return;
    }
    int ref = geo_instances_add_ref(inst, ig ? geometry_ref(ig) : geometry_new());
    static const int COMPS[3] = { GEO_COMP_MESH, GEO_COMP_POINTS, GEO_COMP_CURVES };
    for (int ci = 0; pg && ref >= 0 && ci < 3 && !c->err[0]; ci++) {
        int comp = COMPS[ci];
        uint32_t n = geometry_has(pg, comp) ? geometry_domain_size(pg, comp, GEO_DOMAIN_POINT) : 0;
        if (!n) continue;
        float* sel = eval_field_on(c, node, 1, pg, comp, GEO_DOMAIN_POINT);
        float* rot = eval_field_on(c, node, 3, pg, comp, GEO_DOMAIN_POINT);
        float* scl = eval_field_on(c, node, 4, pg, comp, GEO_DOMAIN_POINT);
        vec3* pos = malloc(sizeof *pos * n);
        uint32_t* src = malloc(sizeof *src * n);
        uint32_t first = inst->count, m = 0;
        if (sel && rot && scl && pos && src && geometry_attr_read(pg, comp, "position", GEO_DOMAIN_POINT, GEO_ATTR_VEC3, pos)) {
            for (uint32_t i = 0; i < n; i++) {
                if (!(sel[i * 4] > 0.0f)) continue;
                mat4 xf = mat4_trs(pos[i], v3(rot[i * 4], rot[i * 4 + 1], rot[i * 4 + 2]), v3(scl[i * 4], scl[i * 4 + 1], scl[i * 4 + 2]));
                if (!geo_instances_add(inst, ref, xf)) break;
                src[m++] = i;
            }
            // the points' attributes go to their instances (the anonymous ones too: a captured field still reads)
            const GeoAttrs* at = &pg->attrs[comp];
            for (int a = 0; a < at->count; a++) {
                const GeoAttr* ga = &at->items[a];
                int sz = geometry_attr_type_size(ga->type);
                char* vals = malloc((size_t)sz * n);
                char* dst = vals && geometry_attr_read(pg, comp, ga->name, GEO_DOMAIN_POINT, ga->type, vals)
                                ? geometry_attr_ensure(out, GEO_COMP_INSTANCES, ga->name, GEO_DOMAIN_INSTANCE, ga->type)
                                : NULL;
                for (uint32_t k = 0; dst && k < m; k++) memcpy(dst + (size_t)(first + k) * sz, vals + (size_t)src[k] * sz, (size_t)sz);
                free(vals);
            }
        } else {
            fail(c, TR("Memória insuficiente."));
        }
        free(sel), free(rot), free(scl), free(pos), free(src);
    }
    set_geo(c, node, 0, out);
}

static void distribute_points(EvalCtx* c, int node) {
    Geometry* mg = input_geometry(c, node, 0);
    float density = input_float(c, node, 2);
    int seed = input_int(c, node, 3, -1000000, 1000000);
    Geometry* out = geometry_new();
    GeoPoints* pts = out ? geometry_points_ensure(out) : NULL;
    if (!pts) {
        geometry_unref(out);
        set_geo(c, node, 0, NULL);
        return;
    }
    if (mg && mg->mesh && mg->mesh->face_count) {
        const Mesh* m = mg->mesh;
        float* sel = eval_field_on(c, node, 1, mg, GEO_COMP_MESH, GEO_DOMAIN_FACE);
        vec3* co = NULL;
        uint32_t* fc = NULL;
        uint32_t n = sel ? gnm_distribute(m, sel, density, seed, &co, &fc) : 0;
        float* nrm = calloc((size_t)(n ? n : 1) * 4, sizeof(float));
        float* rot = calloc((size_t)(n ? n : 1) * 4, sizeof(float));
        if (n && co && nrm && rot && geo_points_resize(pts, n)) {
            memcpy(pts->co, co, sizeof *co * n);
            for (uint32_t i = 0; i < n; i++) {
                vec3 fn = mesh_face_normal(m, fc[i]), r = gnm_rotation_to_normal(fn);
                nrm[i * 4] = fn.x, nrm[i * 4 + 1] = fn.y, nrm[i * 4 + 2] = fn.z;
                rot[i * 4] = r.x, rot[i * 4 + 1] = r.y, rot[i * 4 + 2] = r.z;
            }
            store_anon(out, GEO_COMP_POINTS, GEO_DOMAIN_POINT, node, 1, GEO_ATTR_VEC3, nrm, NULL);
            store_anon(out, GEO_COMP_POINTS, GEO_DOMAIN_POINT, node, 2, GEO_ATTR_VEC3, rot, NULL);
        }
        free(sel), free(co), free(fc), free(nrm), free(rot);
    }
    set_geo(c, node, 0, out);
}

static void capture_attribute(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    GeoVal in = eval_input(c, node, 0);
    if (in.kind != GV_GEO || !in.geo) {
        set_geo(c, node, 0, geometry_new());
        return;
    }
    bool vec = n->prop[0] == 1;
    int dom = n->prop[1] >= 0 && n->prop[1] < GEO_DOMAIN_COUNT ? n->prop[1] : GEO_DOMAIN_POINT;
    Geometry* g = input_geo_mutable(c, node, 0);
    for (int comp = 0; g && comp < GEO_COMP_VOLUME && !c->err[0]; comp++) {
        if (!geometry_has(g, comp) || !geometry_comp_has_domain(comp, dom) || !geometry_domain_size(g, comp, dom)) continue;
        float* v = eval_field_on(c, node, vec ? 2 : 1, g, comp, dom);
        if (v) store_anon(g, comp, dom, node, vec ? 2 : 1, vec ? GEO_ATTR_VEC3 : GEO_ATTR_FLOAT, v, NULL);
        free(v);
    }
    set_geo(c, node, 0, g);
}

// The instances replaced by moved copies of their geometries (recursively), joined with the rest; one reference.
static Geometry* realize(Geometry* g, int depth) {
    if (!g->inst || !g->inst->count || depth > 32) return geometry_ref(g);
    const GeoInstances* in = g->inst;
    Geometry** parts = calloc((size_t)in->count + 1, sizeof *parts);
    if (!parts) return NULL;
    int np = 0;
    Geometry* base = geometry_mutable(geometry_ref(g));
    if (base) geometry_remove_component(base, GEO_COMP_INSTANCES), parts[np++] = base;
    bool ok = base != NULL;
    for (uint32_t i = 0; ok && i < in->count; i++) {
        Geometry* r = realize(in->refs[in->ref[i]], depth + 1);
        Geometry* m = r ? geometry_mutable(r) : NULL;
        if (!m || !geometry_transform(m, in->xform[i])) {
            geometry_unref(m);
            ok = false;
            break;
        }
        parts[np++] = m;
    }
    Geometry* res = ok ? geometry_join(parts, np) : NULL;
    for (int i = 0; i < np; i++) geometry_unref(parts[i]);
    free(parts);
    return res;
}

// --- Zones -------------------------------------------------------------------------------------------------------

// The body of a zone: the nodes between its input and output (fed by the input and feeding the output), the input too.
static void zone_body(EvalCtx* c, int in, int out, uint8_t* body) {
    for (int b = 0; b < c->t->node_count; b++)
        body[b] = b != out && (b == in || (nodetree_depends_on(c->t, b, in) && nodetree_depends_on(c->t, out, b)));
}

static void reset_body(EvalCtx* c, const uint8_t* body) {
    for (int b = 0; b < c->t->node_count; b++) {
        if (!body[b]) continue;
        for (int k = 0; k < NODE_MAX_OUT; k++) {
            if (c->out[b][k].kind == GV_GEO) geometry_unref(c->out[b][k].geo);
            memset(&c->out[b][k], 0, sizeof c->out[b][k]);
        }
        c->state[b] = 0;
    }
}

static void repeat_zone(EvalCtx* c, int node) {
    int ri = geonode_zone_partner(c->t, node);
    if (ri < 0) {
        fail(c, TR("A zona não tem o node de entrada (ou de saída) do par."));
        return;
    }
    int iters = input_int(c, ri, 0, 0, 100000);
    GeoVal start = eval_input(c, ri, 1);
    Geometry* cur = start.kind == GV_GEO && start.geo ? geometry_ref(start.geo) : geometry_new();
    uint8_t* body = calloc(NT_MAX_NODES, 1);
    if (!body || !cur) {
        free(body);
        geometry_unref(cur);
        set_geo(c, node, 0, NULL);
        return;
    }
    zone_body(c, ri, node, body);
    for (int i = 0; i < iters && !c->err[0]; i++) {
        reset_body(c, body);
        c->out[ri][0].kind = GV_VALUE;
        c->out[ri][0].v[0] = (float)i;
        c->out[ri][1].kind = GV_GEO;
        c->out[ri][1].geo = geometry_ref(cur);
        c->state[ri] = 2;
        c->zone_depth++;
        GeoVal v = eval_input(c, node, 0);
        c->zone_depth--;
        Geometry* nx = v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new();
        geometry_unref(cur);
        cur = nx;
        if (!cur) break;
    }
    free(body);
    set_geo(c, node, 0, cur);
}

// The simulation zones' state: per modifier and zone, the geometry of each frame from the start frame on (Blender's
// simulation cache), dropped when the tree changes or the scene is cleared.
#define SIM_SLOTS 32
#define SIM_MAX_STEPS 1000 // frames computed in one evaluation (a jump far ahead: in pieces)
static struct {
    const Scene* s;
    int object, pair;
    char name[TL_MOD_NAME_LEN];
    uint64_t key;
    int start, count, cap;
    Geometry** frames;
} g_sim[SIM_SLOTS];
static int g_sim_next;

static void sim_slot_free(int i) {
    for (int f = 0; f < g_sim[i].count; f++) geometry_unref(g_sim[i].frames[f]);
    free(g_sim[i].frames);
    memset(&g_sim[i], 0, sizeof g_sim[i]);
}

void geonodes_sim_clear(const Scene* s) {
    for (int i = 0; i < SIM_SLOTS; i++)
        if (g_sim[i].s && (!s || g_sim[i].s == s)) sim_slot_free(i);
}

int geonodes_sim_info(const Scene* s, int* frames) {
    int zones = 0, fr = 0;
    for (int i = 0; i < SIM_SLOTS; i++)
        if (g_sim[i].s == s && g_sim[i].count) zones++, fr += g_sim[i].count;
    if (frames) *frames = fr;
    return zones;
}

// The zones in the Simulation tab (sim.h: "Simulações da cena", Limpar caches): one instance per zone with frames.
static int gst_slot(const Scene* s, int i) {
    for (int k = 0; k < SIM_SLOTS; k++)
        if (g_sim[k].s == s && g_sim[k].count && i-- == 0) return k;
    return -1;
}
static int gst_count(const Scene* s) { return geonodes_sim_info(s, NULL); }
static void gst_instance(const Scene* s, int i, char* name, int cap, int* object) {
    int k = gst_slot(s, i);
    if (object) *object = k >= 0 ? g_sim[k].object : -1;
    if (name && cap > 0) snprintf(name, (size_t)cap, "%s", k >= 0 ? g_sim[k].name : "");
}
static void gst_reset(Scene* s, int i) {
    int k = i < 0 ? -1 : gst_slot(s, i);
    if (i < 0) geonodes_sim_clear(s);
    else if (k >= 0) sim_slot_free(k);
    mods_touch(s); // the modifiers evaluate again (from the start frame)
}
static void gst_stats(const Scene* s, int i, SimStats* out) {
    int k = gst_slot(s, i);
    if (k < 0) return;
    out->frames_cached = g_sim[k].count;
    const Geometry* last = g_sim[k].count ? g_sim[k].frames[g_sim[k].count - 1] : NULL;
    out->elements = last && last->mesh ? (int)last->mesh->vert_count : last && last->points ? (int)last->points->count : 0;
    snprintf(out->info, sizeof out->info, TR("quadros %d a %d"), g_sim[k].start, g_sim[k].start + g_sim[k].count - 1);
}
static void gst_freed(Scene* s) { geonodes_sim_clear(s); }

void geonodes_sim_register(void) {
    static const SimType t = { .id = "GEONODES", .name = N_("Zonas de simulação (Geometry Nodes)"), .stage = SIM_STAGE_GEOMETRY, .order = 90,
                               .count = gst_count, .instance = gst_instance, .reset = gst_reset, .stats = gst_stats, .scene_freed = gst_freed };
    sim_type_register(&t);
}

static int sim_slot(EvalCtx* c, int pair) {
    for (int i = 0; i < SIM_SLOTS; i++)
        if (g_sim[i].s == c->s && g_sim[i].object == c->object && g_sim[i].pair == pair && strcmp(g_sim[i].name, c->mod_name) == 0) return i;
    int i = g_sim_next;
    g_sim_next = (g_sim_next + 1) % SIM_SLOTS;
    sim_slot_free(i);
    g_sim[i].s = c->s;
    g_sim[i].object = c->object;
    g_sim[i].pair = pair;
    snprintf(g_sim[i].name, sizeof g_sim[i].name, "%s", c->mod_name ? c->mod_name : "");
    return i;
}

static void simulation_zone(EvalCtx* c, int node) {
    int si = geonode_zone_partner(c->t, node);
    if (si < 0) {
        fail(c, TR("A zona não tem o node de entrada (ou de saída) do par."));
        return;
    }
    int frame = c->s->frame_current, start = c->s->frame_start;
    if (frame < start || !c->mod_name) { // before the start (or a one-off evaluation): what enters
        GeoVal v = eval_input(c, si, 0);
        set_geo(c, node, 0, v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new());
        return;
    }
    int i = sim_slot(c, c->t->nodes[node].prop[0]);
    uint64_t key = geotree_hash(c->t);
    if (g_sim[i].key != key || g_sim[i].start != start) { // the tree or the start changed: from the start again
        for (int f = 0; f < g_sim[i].count; f++) geometry_unref(g_sim[i].frames[f]);
        g_sim[i].count = 0;
        g_sim[i].key = key;
        g_sim[i].start = start;
    }
    int want = frame - start;
    if (want >= g_sim[i].count && want - g_sim[i].count >= SIM_MAX_STEPS) want = g_sim[i].count + SIM_MAX_STEPS - 1;
    if (want >= g_sim[i].cap) {
        int cap = g_sim[i].cap ? g_sim[i].cap : 64;
        while (cap <= want) cap *= 2;
        Geometry** fr = realloc(g_sim[i].frames, sizeof *fr * (size_t)cap);
        if (!fr) {
            fail(c, TR("Memória insuficiente."));
            return;
        }
        g_sim[i].frames = fr;
        g_sim[i].cap = cap;
    }
    uint8_t* body = g_sim[i].count <= want ? calloc(NT_MAX_NODES, 1) : NULL;
    if (body) zone_body(c, si, node, body);
    float fps = c->s->fps > 0.0f ? c->s->fps : 24.0f;
    while (body && g_sim[i].count <= want && !c->err[0]) { // the frames not computed yet, one after the other
        int f = g_sim[i].count;
        Geometry* in = NULL;
        if (f == 0) {
            GeoVal v = eval_input(c, si, 0);
            in = v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new();
        } else {
            in = geometry_ref(g_sim[i].frames[f - 1]);
        }
        reset_body(c, body);
        c->out[si][0].kind = GV_VALUE;
        c->out[si][0].v[0] = f == 0 ? 0.0f : 1.0f / fps;
        c->out[si][1].kind = GV_GEO;
        c->out[si][1].geo = geometry_ref(in);
        c->state[si] = 2;
        c->zone_depth++;
        GeoVal sk = eval_input(c, node, 0);
        Geometry* res = NULL;
        if (sk.kind == GV_VALUE && sk.v[0] > 0.0f) res = geometry_ref(in); // Skip: the state stays
        else {
            GeoVal v = eval_input(c, node, 1);
            res = v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new();
        }
        c->zone_depth--;
        Geometry* keep = owned(res);
        geometry_unref(res);
        geometry_unref(in);
        if (!keep) {
            fail(c, TR("Memória insuficiente."));
            break;
        }
        g_sim[i].frames[g_sim[i].count++] = keep;
    }
    if (body) reset_body(c, body);
    free(body);
    int show = want < g_sim[i].count ? want : g_sim[i].count - 1;
    set_geo(c, node, 0, show >= 0 ? geometry_ref(g_sim[i].frames[show]) : geometry_new());
}

// A geometry output with no mesh borrowed from the stack (only those can be kept between evaluations).
static bool cacheable(const Geometry* g) {
    if (!g || g->mesh_borrowed) return false;
    for (int i = 0; g->inst && i < g->inst->ref_count; i++)
        if (!cacheable(g->inst->refs[i])) return false;
    return true;
}

static void run_geometry_node(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    switch (n->type) {
    case GEO_NODE_TRANSFORM: { // Blender's: scale, then rotate (XYZ Euler), then translate
        vec3 t = input_vec(c, node, 1), r = input_vec(c, node, 2), sc = input_vec(c, node, 3);
        GeoVal in = eval_input(c, node, 0);
        if (in.kind != GV_GEO || !in.geo) {
            set_geo(c, node, 0, geometry_new());
            break;
        }
        if (t.x == 0 && t.y == 0 && t.z == 0 && r.x == 0 && r.y == 0 && r.z == 0 && sc.x == 1 && sc.y == 1 && sc.z == 1) {
            set_geo(c, node, 0, geometry_ref(in.geo)); // nothing moves: the same geometry, shared
            break;
        }
        Geometry* g = input_geo_mutable(c, node, 0);
        if (g && !geometry_transform(g, mat4_trs(t, r, sc))) {
            geometry_unref(g);
            g = NULL;
        }
        set_geo(c, node, 0, g);
        break;
    }
    case GEO_NODE_JOIN: { // the links of the multi-input, in the order they were made (Blender: top to bottom)
        Geometry* parts[NT_MAX_LINKS];
        int np = 0;
        for (int l = 0; l < c->t->link_count; l++) {
            const NodeLink* k = &c->t->links[l];
            if (k->to != node || k->to_sock != 0) continue;
            GeoVal v = eval_output(c, k->from, k->from_sock);
            if (v.kind == GV_GEO && v.geo) parts[np++] = v.geo;
        }
        set_geo(c, node, 0, geometry_join(parts, np));
        break;
    }
    case GEO_NODE_SET_POSITION: set_position(c, node); break;
    case GEO_NODE_STORE_ATTRIBUTE: store_attribute(c, node); break;
    case GEO_NODE_WRANGLE: wrangle(c, node); break;
    case GEO_NODE_INSTANCE_ON_POINTS: instance_on_points(c, node); break;
    case GEO_NODE_DISTRIBUTE_POINTS: distribute_points(c, node); break;
    case GEO_NODE_MESH_GRID:
    case GEO_NODE_MESH_CUBE:
    case GEO_NODE_MESH_UV_SPHERE:
    case GEO_NODE_MESH_ICO_SPHERE:
    case GEO_NODE_MESH_CYLINDER:
    case GEO_NODE_MESH_CONE:
    case GEO_NODE_MESH_LINE:
    case GEO_NODE_MESH_CIRCLE:
    case GEO_NODE_CURVE_LINE:
    case GEO_NODE_CURVE_CIRCLE: primitive(c, node); break;
    case GEO_NODE_CURVE_TO_MESH: node_curve_to_mesh(c, node); break;
    case GEO_NODE_EXTRUDE_MESH: extrude_mesh(c, node); break;
    case GEO_NODE_SUBDIVIDE_MESH:
    case GEO_NODE_SUBDIVISION_SURFACE: subdivide(c, node, n->type == GEO_NODE_SUBDIVIDE_MESH); break;
    case GEO_NODE_MESH_BOOLEAN: mesh_boolean(c, node); break;
    case GEO_NODE_SWITCH: { // Geometry: only the branch chosen is evaluated
        GeoVal sw = eval_input(c, node, 0);
        if (sw.kind == GV_FIELD) {
            fail(c, TR("A Chave de geometria precisa de um valor único, não de um campo."));
            break;
        }
        GeoVal v = eval_input(c, node, sw.kind == GV_VALUE && sw.v[0] > 0.0f ? 6 : 5);
        set_geo(c, node, 2, v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new());
        break;
    }
    case GEO_NODE_CAPTURE_ATTRIBUTE: capture_attribute(c, node); break;
    case GEO_NODE_REALIZE_INSTANCES: {
        GeoVal v = eval_input(c, node, 0);
        set_geo(c, node, 0, v.kind == GV_GEO && v.geo ? realize(v.geo, 0) : geometry_new());
        break;
    }
    case GEO_NODE_REPEAT_OUTPUT: repeat_zone(c, node); break;
    case GEO_NODE_SIM_OUTPUT: simulation_zone(c, node); break;
    default: fail(c, TR("Node não suportado na árvore de geometria.")); break;
    }
}

// The field outputs of a geometry node: fields reading its anonymous attributes.
static void set_anon_outputs(EvalCtx* c, int node, const NodeDef* d) {
    if (!has_anon_outputs(c->t->nodes[node].type)) return;
    for (int k = 0; k < d->nout; k++)
        if (d->out[k].kind != GEOF_GEOMETRY) {
            c->out[node][k].kind = GV_FIELD;
            c->out[node][k].node = (int16_t)node;
            c->out[node][k].sock = (int16_t)k;
        }
}

static void run_node(EvalCtx* c, int node) {
    const Node* n = &c->t->nodes[node];
    if (n->type == GEO_NODE_GROUP_INPUT) {
        set_geo(c, node, 0, geometry_ref(c->input));
        return;
    }
    if (n->type == GEO_NODE_GROUP_OUTPUT || n->type == GEO_NODE_VIEWER) return; // read by the modifier (their inputs)
    if (is_field_node(n)) {
        run_field_node(c, node);
        return;
    }
    if (n->type == GEO_NODE_REPEAT_INPUT || n->type == GEO_NODE_SIM_INPUT) { // reached outside its zone's pass: what enters
        GeoVal v = eval_input(c, node, n->type == GEO_NODE_REPEAT_INPUT ? 1 : 0);
        set_geo(c, node, 1, v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new());
        c->out[node][0].kind = GV_VALUE;
        memset(c->out[node][0].v, 0, sizeof c->out[node][0].v);
        return;
    }
    // A geometry node: from the cache when nothing it depends on changed since the last evaluation (lazy: its inputs are
    // not even evaluated then)
    const NodeDef* d = node_def(n->type);
    bool use_cache = c->cache && !c->zone_depth && n->type != GEO_NODE_SIM_OUTPUT; // a simulation keeps its own state per frame
    uint64_t h = use_cache ? node_hash(c, node) : 0;
    if (use_cache && h && c->cache->hash[node] == h && d) {
        bool all = true;
        for (int k = 0; k < d->nout; k++) all &= c->cache->out[node][k] != NULL || d->out[k].kind != GEOF_GEOMETRY;
        if (all) {
            for (int k = 0; k < d->nout; k++)
                if (c->cache->out[node][k]) set_geo(c, node, k, geometry_ref(c->cache->out[node][k]));
            set_anon_outputs(c, node, d);
            c->reused++;
            return;
        }
    }
    run_geometry_node(c, node);
    if (d) set_anon_outputs(c, node, d);
    c->ran++;
    if (use_cache && h && d && !c->err[0]) { // kept for the next evaluation (outputs that borrow the stack's mesh are not)
        bool ok = true;
        for (int k = 0; k < d->nout; k++)
            if (d->out[k].kind == GEOF_GEOMETRY) ok &= c->out[node][k].kind == GV_GEO && cacheable(c->out[node][k].geo);
        for (int k = 0; k < NODE_MAX_OUT; k++) {
            geometry_unref(c->cache->out[node][k]);
            c->cache->out[node][k] = ok && k < d->nout && c->out[node][k].kind == GV_GEO ? geometry_ref(c->out[node][k].geo) : NULL;
        }
        c->cache->hash[node] = ok ? h : 0;
    }
}

static GeoVal eval_output(EvalCtx* c, int node, int sock) {
    if (node < 0 || node >= c->t->node_count || sock < 0 || sock >= NODE_MAX_OUT) return (GeoVal){ 0 };
    if (c->state[node] == 1) { // links are kept acyclic (nodetree_link), but a damaged file may not be
        fail(c, TR("A árvore de geometria tem um ciclo."));
        return (GeoVal){ 0 };
    }
    if (c->state[node] == 0) {
        c->state[node] = 1;
        run_node(c, node);
        c->state[node] = 2;
    }
    return c->out[node][sock];
}

static void ctx_free(EvalCtx* c) {
    for (int i = 0; i < c->t->node_count; i++)
        for (int k = 0; k < NODE_MAX_OUT; k++)
            if (c->out[i][k].kind == GV_GEO) geometry_unref(c->out[i][k].geo);
}

// ======================================================================================================================
// The modifier
// ======================================================================================================================

// What the last run of each modifier said (the panel shows it): a small table keyed by scene, object and name.
#define ERR_SLOTS 64
static struct {
    const Scene* s;
    int object;
    char name[TL_MOD_NAME_LEN];
    char msg[160];
} g_errs[ERR_SLOTS];
static int g_err_next;

static void remember_error(const Scene* s, int object, const char* name, const char* msg) {
    int slot = -1;
    for (int i = 0; i < ERR_SLOTS; i++)
        if (g_errs[i].s == s && g_errs[i].object == object && strcmp(g_errs[i].name, name) == 0) slot = i;
    if (slot < 0) {
        if (!msg[0]) return;
        slot = g_err_next;
        g_err_next = (g_err_next + 1) % ERR_SLOTS;
    }
    g_errs[slot].s = s;
    g_errs[slot].object = object;
    snprintf(g_errs[slot].name, sizeof g_errs[slot].name, "%s", name);
    snprintf(g_errs[slot].msg, sizeof g_errs[slot].msg, "%s", msg);
}

const char* geonodes_last_error(const Scene* s, int object, const char* modifier_name) {
    for (int i = 0; i < ERR_SLOTS; i++)
        if (g_errs[i].s == s && g_errs[i].object == object && strcmp(g_errs[i].name, modifier_name) == 0) return g_errs[i].msg;
    return "";
}

uint64_t geonodes_stage_key(Scene* s, int object, const Modifier* md, uint64_t h) {
    (void)object;
    const NodeTree* t = geonodes_modifier_tree(s, md);
    uint64_t k = t ? geotree_hash(t) : 0x9e3779b97f4a7c15ull;
    for (int i = 0; t && i < t->node_count; i++) // a simulation zone: every frame is another result
        if (t->nodes[i].type == GEO_NODE_SIM_OUTPUT) {
            k = mix64(k, (uint64_t)(uint32_t)s->frame_current);
            break;
        }
    const Geometry* b = geobake_get(s, md->nodes.bake);
    k ^= (uint64_t)(uintptr_t)b * 0x100000001b3ull + (uint64_t)md->nodes.bake; // a bake made or dropped
    return (h ^ k) * 1099511628211ull;
}

static int find_output(const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == GEO_NODE_GROUP_OUTPUT) return i;
    return -1;
}

// The per-node caches and the statistics of the last evaluation of each modifier (by scene, object and name)
#define CACHE_SLOTS 64
static struct {
    const Scene* s;
    int object;
    char name[TL_MOD_NAME_LEN];
    NodeCache* nc;
    GeoNodesStats st;
} g_cache[CACHE_SLOTS];
static int g_cache_next;
static bool g_cache_on = true;

static void cache_free(NodeCache* nc);

static int cache_slot(const Scene* s, int object, const char* name, bool make) {
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (g_cache[i].s == s && g_cache[i].object == object && strcmp(g_cache[i].name, name) == 0) return i;
    if (!make) return -1;
    int i = g_cache_next;
    g_cache_next = (g_cache_next + 1) % CACHE_SLOTS;
    cache_free(g_cache[i].nc);
    memset(&g_cache[i], 0, sizeof g_cache[i]);
    g_cache[i].s = s;
    g_cache[i].object = object;
    snprintf(g_cache[i].name, sizeof g_cache[i].name, "%s", name);
    return i;
}

void geonodes_set_cache(bool on) { g_cache_on = on; }

bool geonodes_last_stats(const Scene* s, int object, const char* modifier_name, GeoNodesStats* out) {
    int i = cache_slot(s, object, modifier_name, false);
    if (i < 0) return false;
    *out = g_cache[i].st;
    return true;
}

// The Viewer shown: the first Viewer node with "Show in the viewport" on and something linked, -1.
static int find_viewer(const NodeTree* t) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == GEO_NODE_VIEWER && t->nodes[i].prop[0] && nodetree_input_link(t, i, 0) >= 0) return i;
    return -1;
}

int geonodes_active_viewer(const NodeTree* t) { return t ? find_viewer(t) : -1; }

// The group evaluated: the Group Output's geometry (*result) and, when a Viewer is on, its geometry (*viewer). Both one
// reference for the caller (NULL: none). False on a problem (err says which).
static bool evaluate(Scene* s, int object, const Modifier* md, const Mesh* in, Geometry** result, Geometry** viewer, bool* passthrough,
                     char* err, int err_cap) {
    *result = NULL;
    if (viewer) *viewer = NULL;
    if (passthrough) *passthrough = false;
    if (err && err_cap > 0) err[0] = 0;
    Geometry* baked = geobake_get(s, md->nodes.bake);
    if (baked) {
        *result = geometry_ref(baked);
        return true;
    }
    const NodeTree* t = geonodes_modifier_tree(s, md);
    if (!t) {
        if (err && err_cap > 0 && md->nodes.group[0]) snprintf(err, (size_t)err_cap, "%s", TR("O grupo de nodes não existe."));
        return false;
    }
    int o = find_output(t), vw = viewer ? find_viewer(t) : -1;
    if (o < 0) {
        if (err && err_cap > 0) snprintf(err, (size_t)err_cap, "%s", TR("A árvore não tem um node Saída do grupo."));
        return false;
    }
    EvalCtx* c = calloc(1, sizeof *c);
    if (!c) return false;
    c->s = s;
    c->object = object;
    c->t = t;
    c->input = geometry_from_mesh(in);
    c->mod_name = md->name;
    int slot = g_cache_on && (c->input != NULL) ? cache_slot(s, object, md->name, true) : -1;
    if (slot >= 0 && !g_cache[slot].nc) g_cache[slot].nc = calloc(1, sizeof *g_cache[slot].nc);
    c->cache = slot >= 0 ? g_cache[slot].nc : NULL;
    c->input_hash = geometry_hash(c->input); // the per-node cache and the simulation zones' state key
    double t0 = tl_time_seconds();
    const Mesh* keep_template = mb_get_template();
    mb_set_template(NULL); // the nodes build meshes of their own: no stage's template applies
    if (c->input) {
        GeoVal r = eval_input(c, o, 0);
        GeoVal v = vw >= 0 ? eval_input(c, vw, 0) : (GeoVal){ 0 };
        if (!c->err[0]) {
            *result = r.kind == GV_GEO && r.geo ? geometry_ref(r.geo) : geometry_new(); // nothing linked: empty, as Blender's
            if (passthrough) *passthrough = *result == c->input;
            if (vw >= 0) *viewer = v.kind == GV_GEO && v.geo ? geometry_ref(v.geo) : geometry_new();
        }
    } else {
        fail(c, TR("Memória insuficiente."));
    }
    mb_set_template(keep_template);
    if (slot < 0) slot = cache_slot(s, object, md->name, true); // the statistics also without the cache
    if (slot >= 0) {
        g_cache[slot].st.ran = c->ran;
        g_cache[slot].st.reused = c->reused;
        g_cache[slot].st.ms = (tl_time_seconds() - t0) * 1000.0;
        g_cache[slot].st.evaluations++;
    }
    if (err && err_cap > 0) snprintf(err, (size_t)err_cap, "%s", c->err);
    ctx_free(c);
    geometry_unref(c->input);
    free(c);
    return *result != NULL; // made only without a problem
}

Geometry* geonodes_evaluate(Scene* s, int object, const Modifier* md, const Mesh* in, bool* passthrough, char* err, int err_cap) {
    Geometry* r = NULL;
    evaluate(s, object, md, in, &r, NULL, passthrough, err, err_cap);
    return r;
}

// ======================================================================================================================
// What the last evaluation showed (the Spreadsheet, M2f): per scene, object and modifier, a geometry of its own (no
// mesh borrowed from the stack: that one may be freed)
// ======================================================================================================================

#define SHOWN_SLOTS 64
static struct {
    const Scene* s;
    int object;
    char name[TL_MOD_NAME_LEN];
    Geometry* geo;
    bool viewer;
} g_shown[SHOWN_SLOTS];
static int g_shown_next;

// g with every mesh its own (a borrowed one copied); one reference for the caller, NULL without memory.
static Geometry* owned(Geometry* g) {
    if (!g) return NULL;
    bool borrowed = g->mesh_borrowed;
    for (int i = 0; g->inst && i < g->inst->ref_count && !borrowed; i++) borrowed = g->inst->refs[i]->mesh_borrowed;
    if (!borrowed) return geometry_ref(g);
    Geometry* c = geometry_mutable(geometry_ref(g));
    if (c && c->mesh && !geometry_mesh_for_write(c)) {
        geometry_unref(c);
        return NULL;
    }
    for (int i = 0; c && c->inst && i < c->inst->ref_count; i++) {
        if (!c->inst->refs[i]->mesh_borrowed) continue;
        Geometry* r = owned(c->inst->refs[i]);
        if (!r) {
            geometry_unref(c);
            return NULL;
        }
        geometry_unref(c->inst->refs[i]);
        c->inst->refs[i] = r;
    }
    return c;
}

static void remember_shown(const Scene* s, int object, const char* name, Geometry* g, bool viewer) {
    int slot = -1;
    for (int i = 0; i < SHOWN_SLOTS; i++)
        if (g_shown[i].s == s && g_shown[i].object == object && strcmp(g_shown[i].name, name) == 0) slot = i;
    if (slot < 0) {
        if (!g) return;
        slot = g_shown_next;
        g_shown_next = (g_shown_next + 1) % SHOWN_SLOTS;
    }
    Geometry* keep = owned(g);
    geometry_unref(g_shown[slot].geo);
    g_shown[slot].s = s;
    g_shown[slot].object = object;
    snprintf(g_shown[slot].name, sizeof g_shown[slot].name, "%s", name);
    g_shown[slot].geo = keep;
    g_shown[slot].viewer = viewer && keep;
}

Geometry* geonodes_shown(const Scene* s, int object, const char* modifier_name, bool* viewer) {
    if (viewer) *viewer = false;
    for (int i = 0; i < SHOWN_SLOTS; i++)
        if (g_shown[i].s == s && g_shown[i].object == object && strcmp(g_shown[i].name, modifier_name) == 0) {
            if (viewer) *viewer = g_shown[i].viewer;
            return g_shown[i].geo;
        }
    return NULL;
}

static void cache_free(NodeCache* nc) {
    if (!nc) return;
    for (int i = 0; i < NT_MAX_NODES; i++)
        for (int k = 0; k < NODE_MAX_OUT; k++) geometry_unref(nc->out[i][k]);
    free(nc);
}

void geonodes_runtime_free(const Scene* s) {
    for (int i = 0; i < SHOWN_SLOTS; i++)
        if (g_shown[i].s == s) {
            geometry_unref(g_shown[i].geo);
            memset(&g_shown[i], 0, sizeof g_shown[i]);
        }
    for (int i = 0; i < CACHE_SLOTS; i++)
        if (g_cache[i].s == s) {
            cache_free(g_cache[i].nc);
            memset(&g_cache[i], 0, sizeof g_cache[i]);
        }
    for (int i = 0; i < ERR_SLOTS; i++)
        if (g_errs[i].s == s) memset(&g_errs[i], 0, sizeof g_errs[i]);
    geonodes_sim_clear(s);
}

bool geonodes_run(Scene* s, int object, const Modifier* md, const Mesh* in, Mesh* out, bool render, char* err, int err_cap) {
    char e[160] = "";
    bool pass = false;
    Geometry *g = NULL, *vw = NULL;
    evaluate(s, object, md, in, &g, render ? NULL : &vw, &pass, e, sizeof e);
    remember_error(s, object, md->name, e);
    if (err && err_cap > 0) snprintf(err, (size_t)err_cap, "%s", e);
    Geometry* shown = vw ? vw : g; // the viewport shows the Viewer's geometry while one is on (Blender's viewer)
    if (!render) remember_shown(s, object, md->name, pass && !vw ? NULL : shown, vw != NULL);
    bool changed = false;
    if (shown && (vw || !pass)) {
        const Mesh* keep_template = mb_get_template();
        mb_set_template(NULL);
        changed = geometry_to_mesh(shown, out);
        mb_set_template(keep_template);
        if (!changed) memset(out, 0, sizeof *out);
    }
    geometry_unref(g);
    geometry_unref(vw);
    return changed; // false: the input passes through (no group, a problem, or the input itself came out)
}

// ======================================================================================================================
// Bakes
// ======================================================================================================================

bool geonodes_bake(Scene* s, int mod, char* err, int err_cap) {
    if (err && err_cap > 0) err[0] = 0;
    if (mod < 0 || mod >= s->mods.count || s->mods.items[mod].type != MOD_GEOMETRY_NODES) return false;
    Modifier* md = &s->mods.items[mod];
    int object = md->object;
    if (object < 0 || object >= s->object_count || s->objects[object].mesh < 0) return false;
    if (md->nodes.bake) geonodes_bake_clear(s, mod);
    // the stack up to this modifier: the ones from it on turned off for the viewport for a moment
    int idx[TL_MOD_MAX_PER_OBJECT];
    int n = mods_of_object(s, object, idx, TL_MOD_MAX_PER_OBJECT), at = -1;
    uint32_t flags[TL_MOD_MAX_PER_OBJECT];
    for (int k = 0; k < n; k++) {
        flags[k] = s->mods.items[idx[k]].flags;
        if (idx[k] == mod) at = k;
        if (at >= 0) s->mods.items[idx[k]].flags &= ~(uint32_t)MODF_VIEWPORT;
    }
    Mesh* stack_in = mods_eval_export(s, object, true, false); // NULL: the mesh itself
    for (int k = 0; k < n; k++) s->mods.items[idx[k]].flags = flags[k];
    md = &s->mods.items[mod];
    const Mesh* in = stack_in ? stack_in : &s->meshes[s->objects[object].mesh];
    bool pass = false;
    Geometry* g = geonodes_evaluate(s, object, md, in, &pass, err, err_cap);
    if (g && pass) { // the input itself: a copy of its own (the bake must not borrow the object's mesh)
        Geometry* c = geometry_mutable(geometry_ref(g));
        Mesh* m = c ? geometry_mesh_for_write(c) : NULL;
        geometry_unref(g);
        g = m ? c : NULL;
        if (!m) geometry_unref(c);
    }
    if (g && g->mesh_borrowed && !geometry_mesh_for_write(g)) { // a node passed the input's mesh on
        geometry_unref(g);
        g = NULL;
    }
    int id = g ? geobake_store(s, g, 0) : 0;
    geometry_unref(g);
    if (stack_in) mods_mesh_delete(stack_in);
    if (!id) {
        if (err && err_cap > 0 && !err[0]) snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    md->nodes.bake = id;
    mods_touch(s);
    return true;
}

void geonodes_bake_clear(Scene* s, int mod) {
    if (mod < 0 || mod >= s->mods.count || s->mods.items[mod].type != MOD_GEOMETRY_NODES) return;
    Modifier* md = &s->mods.items[mod];
    int id = md->nodes.bake;
    md->nodes.bake = 0;
    bool used = false; // a duplicated modifier may share it
    for (int i = 0; i < s->mods.count; i++)
        if (s->mods.items[i].type == MOD_GEOMETRY_NODES && s->mods.items[i].nodes.bake == id) used = true;
    if (!used) geobake_remove(s, id);
    mods_touch(s);
}

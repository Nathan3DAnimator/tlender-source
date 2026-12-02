// MCP tools, F2: mesh_select and mesh_op (contracts in mcp_mesh.h, mcp_tool_util.h and
// notas-dev/mcp-modelagem-auditoria.md "Fase 1: contratos"): the selection by indices and the operators of mesh_ops.h
// on it, without a mouse. Every call is atomic: a snapshot before, the integrity check after, and on any failure the
// mesh goes back as it was. Main thread; CPU data only.
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_mesh.h"
#include "mcp_tool_util.h"
#include "mesh_merge.h"
#include "mesh_ops.h"
#include "mesh_undo.h"
#include "scene.h"

// Tests only (test_mcp_meshop.c): runs right after an operator, to break its result and see the mesh put back.
void (*g_mcp_meshop_fault)(Mesh* m);

#define OP_LIST_MAX MCP_SELECTED_LIST_MAX
#define OP_WORK_MAX 4000000.0 // new vertices an operator may be asked for (cuts, segments, steps times the selection)

enum { SEL_NONE = 0, SEL_VERTS, SEL_EDGES, SEL_FACES, DOMAIN_LIMITED };

typedef struct SelArgs {
    int domain; // SEL_*: which list was given
    uint32_t* v;
    uint32_t n;
} SelArgs;

static bool known_keys(McpCall* c, const JsonValue* obj, const char* where, const char* const* keys) {
    for (uint32_t i = 0; i < obj->count; i++) {
        bool known = false;
        for (int k = 0; keys[k]; k++) known |= strcmp(obj->members[i].key, keys[k]) == 0;
        if (!known) {
            char list[240] = "";
            for (int k = 0; keys[k]; k++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", keys[k]);
            mcp_fail(c, "%s has no \"%s\"; it takes:%s", where, obj->members[i].key, list[0] ? list : " nothing");
            return false;
        }
    }
    return true;
}

static bool arg_flag(McpCall* c, const char* key, bool def, bool* out) {
    const JsonValue* v = mcp_arg(c, key);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_TRUE && v->type != JSON_FALSE) {
        mcp_fail(c, "\"%s\" is true or false", key);
        return false;
    }
    *out = v->type == JSON_TRUE;
    return true;
}

static bool arg_range(McpCall* c, const char* key, double def, double lo, double hi, float* out) {
    const JsonValue* v = mcp_arg(c, key);
    *out = (float)def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= lo && v->num <= hi)) {
        mcp_fail(c, "\"%s\" is a number from %g to %g", key, lo, hi);
        return false;
    }
    *out = (float)v->num;
    return true;
}

static bool arg_count(McpCall* c, const char* key, int def, int lo, int hi, int* out) {
    const JsonValue* v = mcp_arg(c, key);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || v->num != floor(v->num) || !(v->num >= lo && v->num <= hi)) {
        mcp_fail(c, "\"%s\" is a whole number from %d to %d", key, lo, hi);
        return false;
    }
    *out = (int)v->num;
    return true;
}

// Exactly three finite numbers; *given tells whether the key was there.
static bool arg_xyz(McpCall* c, const char* key, vec3* out, bool* given) {
    const JsonValue* v = mcp_arg(c, key);
    if (given) *given = v != NULL;
    if (!v) return true;
    bool ok = v->type == JSON_ARRAY && v->count == 3;
    float f[3] = { 0, 0, 0 };
    for (int i = 0; ok && i < 3; i++) {
        f[i] = (float)v->items[i].num;
        ok = v->items[i].type == JSON_NUMBER && isfinite(f[i]) && fabsf(f[i]) <= MCP_MESH_MAX_COORD;
    }
    if (!ok) {
        mcp_fail(c, "\"%s\" is [x,y,z] with finite numbers within 1e6", key);
        return false;
    }
    *out = v3(f[0], f[1], f[2]);
    return true;
}

// The list of "verts", "edges" or "faces" (at most one of them), checked against the mesh.
static bool read_selection(McpCall* c, const Mesh* m, SelArgs* s) {
    static const char* const names[3] = { "verts", "edges", "faces" };
    uint32_t limit[3] = { m->vert_count, m->edge_count + m->loose_count, m->face_count };
    for (int k = 0; k < 3; k++) {
        if (!mcp_arg(c, names[k])) continue;
        if (s->domain) {
            free(s->v);
            s->v = NULL;
            mcp_fail(c, "give one list only: \"verts\", \"edges\" or \"faces\"");
            return false;
        }
        if (!mcp_arg_indices(c, names[k], limit[k], limit[k], true, &s->v, &s->n)) return false;
        s->domain = SEL_VERTS + k;
    }
    return true;
}

static void apply_selection(Mesh* m, const SelArgs* s, int mode) {
    if (s->domain == SEL_VERTS) mcp_mesh_select_verts(m, s->v, s->n, mode);
    else if (s->domain == SEL_EDGES) mcp_mesh_select_edges(m, s->v, s->n, mode);
    else if (s->domain == SEL_FACES) mcp_mesh_select_faces(m, s->v, s->n, mode);
}

// The edges selected beyond the asked ones (both ends selected), the first up to cap written to extra.
static uint32_t implied_edges(const Mesh* m, const uint32_t* asked, uint32_t n, uint32_t* extra, uint32_t cap) {
    uint32_t total = m->edge_count + m->loose_count;
    uint8_t* is_asked = calloc(total ? total : 1, 1);
    if (!is_asked) return 0;
    for (uint32_t i = 0; i < n; i++)
        if (asked[i] < total) is_asked[asked[i]] = 1;
    uint32_t count = 0;
    for (uint32_t e = 0; e < total; e++) {
        if (is_asked[e] || !mesh_edge_selected(m, e)) continue;
        if (count < cap) extra[count] = e;
        count++;
    }
    free(is_asked);
    return count;
}

static void jw_indices(JsonWriter* w, const char* key, const uint32_t* v, uint32_t n) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (uint32_t i = 0; i < n; i++) jw_int(w, v[i]);
    jw_arr_end(w);
}

static void jw_total(JsonWriter* w, const char* key, uint32_t v, uint32_t e, uint32_t f) {
    jw_key(w, key);
    jw_obj_begin(w);
    jw_kint(w, "v", v);
    jw_kint(w, "e", e);
    jw_kint(w, "f", f);
    jw_obj_end(w);
}

// --- mesh_select ------------------------------------------------------------------------------------------------------

static int t_mesh_select(McpCall* c) {
    static const char* const keys[] = { "object", "verts", "edges", "faces", "all", "mode", "topo", NULL };
    if (!known_keys(c, c->args, "mesh_select", keys)) return MCP_DONE;
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", false, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const char* ms = mcp_arg_str(c, "mode", "set");
    int mode = strcmp(ms, "set") == 0 ? MCP_SEL_SET : strcmp(ms, "add") == 0 ? MCP_SEL_ADD : strcmp(ms, "remove") == 0 ? MCP_SEL_REMOVE : -1;
    if (mode < 0) return mcp_fail(c, "\"mode\": set, add or remove");
    bool all = false;
    if (!arg_flag(c, "all", false, &all)) return MCP_DONE;
    SelArgs s = { 0 };
    if (!read_selection(c, m, &s)) return MCP_DONE;
    if (!s.domain == !mcp_arg(c, "all")) {
        free(s.v);
        return mcp_fail(c, "give one of \"verts\", \"edges\", \"faces\" (indices) or \"all\" (true: everything, false: nothing)");
    }
    uint8_t* before = malloc(m->vert_count ? m->vert_count : 1);
    uint8_t* had_face = calloc(m->face_count ? m->face_count : 1, 1);
    uint8_t* had_edge = calloc(m->edge_count + m->loose_count ? m->edge_count + m->loose_count : 1, 1);
    if (!before || !had_face || !had_edge) {
        free(before);
        free(had_face);
        free(had_edge);
        free(s.v);
        return mcp_fail(c, "out of memory: nothing was changed");
    }
    if (m->vert_count) memcpy(before, m->vsel, m->vert_count);
    for (uint32_t f = 0; f < m->face_count; f++) had_face[f] = mesh_face_selected(m, f);
    for (uint32_t e = 0; e < m->edge_count + m->loose_count; e++) had_edge[e] = mesh_edge_selected(m, e);
    if (!s.domain) {
        // set: everything or nothing; add / remove with "all": false add or take away nothing
        if (mode == MCP_SEL_SET || all) mesh_select_all(m, all && mode != MCP_SEL_REMOVE);
        m->overlay_dirty = true;
    } else apply_selection(m, &s, mode);
    // what ended up selected without being asked (nor selected before, when adding)
    uint32_t extra[MCP_WARN_LIST_MAX], n_extra = 0;
    int kind = mode == MCP_SEL_REMOVE ? SEL_NONE : s.domain;
    if (kind == SEL_FACES || kind == SEL_EDGES) {
        bool faces = kind == SEL_FACES;
        uint32_t total = faces ? m->face_count : m->edge_count + m->loose_count;
        uint8_t* asked = faces ? had_face : had_edge;
        if (mode == MCP_SEL_SET) memset(asked, 0, total);
        for (uint32_t i = 0; i < s.n; i++) asked[s.v[i]] = 1;
        for (uint32_t i = 0; i < total; i++) {
            if (asked[i] || !(faces ? mesh_face_selected(m, i) : mesh_edge_selected(m, i))) continue;
            if (n_extra < MCP_WARN_LIST_MAX) extra[n_extra] = i;
            n_extra++;
        }
    }
    if (m->vert_count && memcmp(before, m->vsel, m->vert_count) != 0) {
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "mesh_select %s", c->host->scene->objects[obj].name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_total(&w, "selected", mesh_selected_vert_count(m), mesh_selected_edge_count(m), mesh_selected_face_count(m));
    jw_kint(&w, "topo", m->topo_stamp);
    if (n_extra) {
        bool faces = kind == SEL_FACES;
        jw_indices(&w, faces ? "implied_faces" : "implied_edges", extra, n_extra < MCP_WARN_LIST_MAX ? n_extra : MCP_WARN_LIST_MAX);
        jw_kint(&w, faces ? "implied_faces_total" : "implied_edges_total", n_extra);
    }
    mcp_jw_shared_with(&w, c->host->scene, mi, obj);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    free(before);
    free(had_face);
    free(had_edge);
    free(s.v);
    return MCP_DONE;
}

// --- The operators ----------------------------------------------------------------------------------------------------

typedef struct OpParams {
    float offset;
    bool has_offset, has_move;
    vec3 move;
    InsetParams inset;
    int domain; // delete / dissolve: SEL_* (0: from the list given), DOMAIN_LIMITED
    BevelParams bevel;
    LoopCutParams loopcut;
    BridgeParams bridge;
    GridFillParams grid;
    int cuts;         // subdivide
    float smoothness; // subdivide
    float angle;      // dissolve limited (radians)
    float distance;   // merge_by_distance
    SpinParams spin;
    BisectParams bisect;
    bool inside;      // recalc_normals
} OpParams;

typedef struct OpRun {
    Mesh* m;
    const SelArgs* sel;
    OpParams p;
    char why[240]; // why the operator did nothing ("": the op's hint)
    uint32_t lost_weights; // bevel of an edges list: bevel weights of other edges that could not be carried over
} OpRun;

typedef struct OpDef {
    const char* name;
    const char* const* keys;         // the keys of "params"
    bool (*parse)(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p); // c->args is "params"; NULL: none
    uint32_t (*run)(OpRun* r);       // how many elements it made or changed (0: nothing to do)
    bool strict_edges;               // an "edges" list must not select other edges (without allow_implied)
    bool takes_list;                 // "verts" / "edges" / "faces" select before it runs
    const char* hint;                // when it made nothing
} OpDef;

static const char* const k_no_keys[] = { NULL };

// --- extrude ----------------------------------------------------------------------------------------------------------

static const char* const k_extrude_keys[] = { "offset", "move", NULL };

static bool parse_extrude(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    p->has_offset = mcp_arg(c, "offset") != NULL;
    if (!arg_range(c, "offset", 0, -MCP_MESH_MAX_COORD, MCP_MESH_MAX_COORD, &p->offset) || !arg_xyz(c, "move", &p->move, &p->has_move))
        return false;
    if (p->has_offset && p->has_move) {
        mcp_fail(c, "\"extrude\" takes \"offset\" (along the region's normal) or \"move\" [x,y,z], not both");
        return false;
    }
    return true;
}

static uint32_t run_extrude(OpRun* r) {
    Mesh* m = r->m;
    int mode = r->sel->domain == SEL_FACES ? SELECT_FACE : r->sel->domain == SEL_EDGES ? SELECT_EDGE : SELECT_VERTEX;
    uint32_t v0 = m->vert_count, f0 = m->face_count, e0 = m->edge_count + m->loose_count;
    vec3 normal = v3(0, 0, 0);
    ExtrudeResult res = mesh_extrude_mode(m, mode, &normal);
    if (res == EXTRUDE_NONE) return 0;
    vec3 by = r->p.move;
    if (r->p.has_offset) {
        if (res != EXTRUDE_REGION || v3_len(normal) < 0.5f) {
            snprintf(r->why, sizeof r->why,
                     "\"offset\" needs a face region with an average normal (edges, vertices or a closed surface have none): use \"move\" [x,y,z]");
            return 0;
        }
        by = v3_scale(v3_norm(normal), r->p.offset);
    }
    if ((r->p.has_offset || r->p.has_move) && (by.x != 0 || by.y != 0 || by.z != 0)) {
        uint32_t* moved = malloc(sizeof *moved * (m->vert_count ? m->vert_count : 1));
        if (!moved) {
            snprintf(r->why, sizeof r->why, "out of memory moving the new vertices");
            return 0;
        }
        uint32_t n = 0;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) {
                m->co[v] = v3_add(m->co[v], by);
                moved[n++] = v;
            }
        mesh_update_positions_verts(m, moved, n);
        free(moved);
    }
    uint32_t made = m->face_count > f0 ? m->face_count - f0 : 0;
    if (!made) made = m->vert_count > v0 ? m->vert_count - v0 : 0;
    if (!made) made = m->edge_count + m->loose_count > e0 ? m->edge_count + m->loose_count - e0 : 1;
    return made;
}

// --- extrude_individual -----------------------------------------------------------------------------------------------

static const char* const k_offset_keys[] = { "offset", NULL };

static bool parse_offset(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    return arg_range(c, "offset", 0, -MCP_MESH_MAX_COORD, MCP_MESH_MAX_COORD, &p->offset);
}

static uint32_t run_extrude_individual(OpRun* r) { return mesh_extrude_individual(r->m, r->p.offset); }

// --- inset ------------------------------------------------------------------------------------------------------------

static const char* const k_inset_keys[] = { "thickness", "depth", "individual", NULL };

static bool parse_inset(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    inset_params_default(&p->inset);
    if (!arg_range(c, "thickness", 0, 0, MCP_MESH_MAX_COORD, &p->inset.thickness) ||
        !arg_range(c, "depth", 0, -MCP_MESH_MAX_COORD, MCP_MESH_MAX_COORD, &p->inset.depth) ||
        !arg_flag(c, "individual", false, &p->inset.use_individual))
        return false;
    if (p->inset.thickness == 0.0f && p->inset.depth == 0.0f) {
        mcp_fail(c, "\"inset\" needs \"thickness\" (> 0, meters) or \"depth\" in params");
        return false;
    }
    return true;
}

static uint32_t run_inset(OpRun* r) { return mesh_inset(r->m, &r->p.inset); }

// --- delete -----------------------------------------------------------------------------------------------------------

static const char* const k_delete_keys[] = { "domain", NULL };

// "domain": verts, edges or faces ("limited" too when limited is set); without it, the list given.
static bool parse_domain(McpCall* c, const SelArgs* sel, OpParams* p, const char* op) {
    const char* d = mcp_arg_str(c, "domain", NULL);
    if (!d && !mcp_arg(c, "domain")) {
        p->domain = sel->domain;
        if (p->domain) return true;
    } else {
        p->domain = !d ? 0 : strcmp(d, "verts") == 0 ? SEL_VERTS : strcmp(d, "edges") == 0 ? SEL_EDGES : strcmp(d, "faces") == 0 ? SEL_FACES : 0;
        if (p->domain) return true;
    }
    mcp_fail(c, "\"%s\" takes params.domain: \"verts\", \"edges\" or \"faces\"", op);
    return false;
}

static bool parse_delete(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    return parse_domain(c, sel, p, "delete");
}

static uint32_t run_delete(OpRun* r) {
    Mesh* m = r->m;
    uint32_t v0 = m->vert_count, l0 = m->loose_count, f0 = m->face_count;
    mesh_delete(m, r->p.domain == SEL_VERTS ? SELECT_VERTEX : r->p.domain == SEL_EDGES ? SELECT_EDGE : SELECT_FACE);
    return (v0 > m->vert_count ? v0 - m->vert_count : 0) + (l0 > m->loose_count ? l0 - m->loose_count : 0) +
           (f0 > m->face_count ? f0 - m->face_count : 0);
}

// --- Positions as keys (what was made; bevel weights carried across a topology change) ---------------------------------

typedef struct Key {
    uint64_t k;
    uint32_t at;
    uint32_t used;
} Key;

static int cmp_key(const void* a, const void* b) {
    const Key *x = a, *y = b;
    if (x->k != y->k) return x->k < y->k ? -1 : 1;
    return x->at < y->at ? -1 : x->at > y->at;
}

static uint64_t mix(uint64_t x) {
    x += 0x9E3779B97F4A7C15ull;
    x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
    x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

static uint64_t pos_key(vec3 p) {
    uint32_t b[3];
    float f[3] = { p.x + 0.0f, p.y + 0.0f, p.z + 0.0f }; // -0 as 0
    memcpy(b, f, sizeof b);
    return mix(mix(mix(b[0]) ^ b[1]) ^ b[2]);
}

// The first key not under k in the sorted list.
static uint32_t lower_key(const Key* list, uint32_t n, uint64_t k) {
    uint32_t lo = 0, hi = n;
    while (lo < hi) {
        uint32_t mid = lo + (hi - lo) / 2;
        if (list[mid].k < k) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}

// An edge as the places of its two ends, either way round.
static uint64_t edge_pos_key(const Mesh* m, uint32_t e) {
    uint64_t a = pos_key(m->co[m->edges[e][0]]), b = pos_key(m->co[m->edges[e][1]]);
    return mix(a < b ? mix(a) ^ b : mix(b) ^ a);
}

// An operator asked for an absurd amount of new geometry is refused before it runs.
static bool within_work(OpRun* r, double per, const char* what) {
    double n = (double)mesh_selected_edge_count(r->m) + (double)mesh_selected_vert_count(r->m);
    if (n * per <= OP_WORK_MAX) return true;
    snprintf(r->why, sizeof r->why, "too much geometry for one call (%.0f selected elements times %.0f): lower \"%s\" or select less", n, per, what);
    return false;
}

// --- bevel ------------------------------------------------------------------------------------------------------------

static const char* const k_bevel_keys[] = { "offset", "segments", "profile", "vertices", "clamp_overlap", NULL };

static bool parse_bevel(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    bevel_params_default(&p->bevel);
    if (!arg_range(c, "offset", 0, 0, MCP_MESH_MAX_COORD, &p->bevel.offset) || !arg_count(c, "segments", 1, 1, 100, &p->bevel.segments) ||
        !arg_range(c, "profile", 0.5, 0, 1, &p->bevel.profile) || !arg_flag(c, "vertices", false, &p->bevel.vertices) ||
        !arg_flag(c, "clamp_overlap", p->bevel.clamp_overlap, &p->bevel.clamp_overlap))
        return false;
    p->bevel.offset_type = BEVEL_OFFSET;
    p->bevel.use_weights = false;
    if (!(p->bevel.offset > 0.0f)) {
        mcp_fail(c, "\"bevel\" needs params.offset > 0 (meters)");
        return false;
    }
    return true;
}

typedef struct SavedWeight {
    uint64_t key;
    float w;
} SavedWeight;

// The selection lives on the vertices, so the vertices of the asked edges may select other edges too. To bevel the
// asked edges only, they alone get bevel weight 1 and the operator runs by weight; afterwards the mesh's own weights
// go back onto the edges that are still at the same place (the others are counted in lost_weights).
static uint32_t bevel_listed(OpRun* r) {
    Mesh* m = r->m;
    for (uint32_t i = 0; i < r->sel->n; i++)
        if (r->sel->v[i] >= m->edge_count) {
            snprintf(r->why, sizeof r->why, "edge %u is a loose edge: bevel works on the edges of faces", r->sel->v[i]);
            return 0;
        }
    uint32_t cap = m->edge_count ? m->edge_count : 1;
    uint8_t* asked = calloc(cap, 1);
    SavedWeight* saved = malloc(sizeof *saved * cap);
    float* w = mesh_edge_values(m, false);
    if (!asked || !saved || !w) {
        free(asked);
        free(saved);
        snprintf(r->why, sizeof r->why, "out of memory");
        return 0;
    }
    for (uint32_t i = 0; i < r->sel->n; i++) asked[r->sel->v[i]] = 1;
    uint32_t n_saved = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!asked[e] && w[e] > 0.0f) saved[n_saved++] = (SavedWeight){ edge_pos_key(m, e), w[e] };
        w[e] = asked[e] ? 1.0f : 0.0f;
    }
    free(asked);
    BevelParams p = r->p.bevel;
    p.use_weights = true;
    uint32_t made = mesh_bevel(m, &p);
    if (made) {
        Key* now = malloc(sizeof *now * (m->edge_count ? m->edge_count : 1));
        if (m->ebweight && m->edge_count) memset(m->ebweight, 0, sizeof *m->ebweight * m->edge_count);
        for (uint32_t e = 0; now && e < m->edge_count; e++) now[e] = (Key){ edge_pos_key(m, e), e, 0 };
        if (now) qsort(now, m->edge_count, sizeof *now, cmp_key);
        for (uint32_t i = 0; i < n_saved; i++) {
            uint32_t at = now ? lower_key(now, m->edge_count, saved[i].key) : 0;
            if (now && at < m->edge_count && now[at].k == saved[i].key) mesh_set_edge_bweight(m, now[at].at, saved[i].w);
            else r->lost_weights++;
        }
        free(now);
        m->revision++;
    }
    free(saved);
    return made;
}

static uint32_t run_bevel(OpRun* r) {
    double per = r->p.bevel.segments + 1.0;
    if (!within_work(r, per * per, "segments")) return 0;
    if (r->sel->domain == SEL_EDGES && !r->p.bevel.vertices) return bevel_listed(r);
    return mesh_bevel(r->m, &r->p.bevel);
}

// --- loopcut ----------------------------------------------------------------------------------------------------------

static const char* const k_loopcut_keys[] = { "edge", "cuts", "slide", NULL };

static bool parse_loopcut(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)sel;
    loopcut_params_default(&p->loopcut);
    const JsonValue* e = mcp_arg(c, "edge");
    if (!e || e->type != JSON_NUMBER || e->num != floor(e->num) || !(e->num >= 0 && e->num < (double)m->edge_count)) {
        mcp_fail(c,
                 "\"loopcut\" needs params.edge, a face edge from 0 to %u: the cut crosses the ring of quads through it (get_mesh what=edges "
                 "lists them)",
                 m->edge_count ? m->edge_count - 1 : 0);
        return false;
    }
    p->loopcut.edge = (uint32_t)e->num;
    if (!arg_count(c, "cuts", 1, 1, 100, &p->loopcut.cuts) || !arg_range(c, "slide", 0, -1, 1, &p->loopcut.slide)) return false;
    if (p->loopcut.cuts > 1 && p->loopcut.slide != 0.0f) {
        mcp_fail(c, "\"slide\" works with a single cut: leave it out or use \"cuts\": 1");
        return false;
    }
    return true;
}

static uint32_t run_loopcut(OpRun* r) { return mesh_loopcut(r->m, &r->p.loopcut); }

// --- subdivide --------------------------------------------------------------------------------------------------------

static const char* const k_subdivide_keys[] = { "cuts", "smoothness", NULL };

static bool parse_subdivide(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    return arg_count(c, "cuts", 1, 1, 100, &p->cuts) && arg_range(c, "smoothness", 0, 0, 1000, &p->smoothness);
}

static uint32_t run_subdivide(OpRun* r) {
    if (!within_work(r, (double)r->p.cuts * r->p.cuts, "cuts")) return 0;
    return mesh_subdivide(r->m, r->p.cuts, r->p.smoothness);
}

// --- bridge, fill, grid_fill --------------------------------------------------------------------------------------------

static const char* const k_bridge_keys[] = { "cuts", NULL };

static bool parse_bridge(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    bridge_params_default(&p->bridge);
    return arg_count(c, "cuts", 0, 0, 100, &p->bridge.cuts);
}

static uint32_t run_bridge(OpRun* r) {
    if (!within_work(r, r->p.bridge.cuts + 1.0, "cuts")) return 0;
    return mesh_bridge_loops(r->m, &r->p.bridge);
}

static uint32_t run_fill(OpRun* r) { return mesh_fill(r->m); }

static const char* const k_grid_keys[] = { "span", "offset", NULL };

static bool parse_grid(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    return arg_count(c, "span", 0, 0, 1000, &p->grid.span) && arg_count(c, "offset", 0, -100000, 100000, &p->grid.offset);
}

static uint32_t run_grid_fill(OpRun* r) { return mesh_grid_fill(r->m, &r->p.grid); }

// --- dissolve ---------------------------------------------------------------------------------------------------------

static const char* const k_dissolve_keys[] = { "domain", "angle", NULL };

static bool parse_dissolve(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    const char* d = mcp_arg_str(c, "domain", "");
    float degrees = 5.0f;
    if (!arg_range(c, "angle", 5, 0, 180, &degrees)) return false;
    p->angle = TL_DEG2RAD(degrees);
    if (strcmp(d, "limited") == 0) {
        p->domain = DOMAIN_LIMITED;
        return true;
    }
    if (mcp_arg(c, "angle")) {
        mcp_fail(c, "\"angle\" belongs to domain \"limited\"");
        return false;
    }
    return parse_domain(c, sel, p, "dissolve");
}

static uint32_t run_dissolve(OpRun* r) {
    switch (r->p.domain) {
    case SEL_VERTS: return mesh_dissolve_verts(r->m, false);
    case SEL_EDGES: return mesh_dissolve_edges(r->m, true);
    case SEL_FACES: return mesh_dissolve_faces(r->m, false);
    default: return mesh_dissolve_limited(r->m, r->p.angle, false);
    }
}

// --- merge_by_distance ------------------------------------------------------------------------------------------------

static const char* const k_merge_keys[] = { "distance", NULL };

static bool parse_merge(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    return arg_range(c, "distance", 0.0001, 0, MCP_MESH_MAX_COORD, &p->distance);
}

static uint32_t run_merge(OpRun* r) {
    MergeDistOptions o;
    merge_dist_options_default(&o);
    o.dist = r->p.distance;
    MergeStats st;
    memset(&st, 0, sizeof st);
    return mesh_merge_by_distance(r->m, &o, &st);
}

// --- spin, bisect -------------------------------------------------------------------------------------------------------

static const char* const k_spin_keys[] = { "steps", "angle", "center", "axis", "dupli", NULL };

static bool parse_spin(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    float degrees = 90.0f;
    p->spin.center = v3(0, 0, 0);
    p->spin.axis = v3(0, 0, 1);
    if (!arg_count(c, "steps", 12, 1, 1000, &p->spin.steps) || !arg_range(c, "angle", 90, -3600, 3600, &degrees) ||
        !arg_xyz(c, "center", &p->spin.center, NULL) || !arg_xyz(c, "axis", &p->spin.axis, NULL) || !arg_flag(c, "dupli", false, &p->spin.dupli))
        return false;
    if (!(v3_len(p->spin.axis) > 1e-6f) || degrees == 0.0f) {
        mcp_fail(c, "\"spin\" needs a non zero \"axis\" and \"angle\" (degrees)");
        return false;
    }
    p->spin.axis = v3_norm(p->spin.axis);
    p->spin.angle = TL_DEG2RAD(degrees);
    return true;
}

static uint32_t run_spin(OpRun* r) {
    if (!within_work(r, r->p.spin.steps, "steps")) return 0;
    return mesh_spin(r->m, &r->p.spin);
}

static const char* const k_bisect_keys[] = { "co", "no", "fill", "clear_inner", "clear_outer", NULL };

static bool parse_bisect(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    bool has_co = false, has_no = false;
    if (!arg_xyz(c, "co", &p->bisect.co, &has_co) || !arg_xyz(c, "no", &p->bisect.no, &has_no) || !arg_flag(c, "fill", false, &p->bisect.fill) ||
        !arg_flag(c, "clear_inner", false, &p->bisect.clear_inner) || !arg_flag(c, "clear_outer", false, &p->bisect.clear_outer))
        return false;
    if (!has_co || !has_no || !(v3_len(p->bisect.no) > 1e-6f)) {
        mcp_fail(c, "\"bisect\" needs params.co [x,y,z] (a point of the plane) and params.no [x,y,z] (its normal, not zero), mesh space");
        return false;
    }
    p->bisect.no = v3_norm(p->bisect.no);
    p->bisect.threshold = 0.0001f;
    return true;
}

static uint32_t run_bisect(OpRun* r) { return mesh_bisect(r->m, &r->p.bisect); }

// --- recalc_normals, flip, triangulate, poke ----------------------------------------------------------------------------

static const char* const k_recalc_keys[] = { "inside", NULL };

static bool parse_recalc(McpCall* c, const Mesh* m, const SelArgs* sel, OpParams* p) {
    (void)m;
    (void)sel;
    return arg_flag(c, "inside", false, &p->inside);
}

static uint32_t run_recalc(OpRun* r) { return mesh_normals_make_consistent(r->m, r->p.inside); }
static uint32_t run_flip(OpRun* r) { return mesh_flip_normals(r->m); }
static uint32_t run_triangulate(OpRun* r) { return mesh_triangulate(r->m); }
static uint32_t run_poke(OpRun* r) { return mesh_poke(r->m, r->p.offset); }

// --- The list ---------------------------------------------------------------------------------------------------------

static const OpDef k_ops[] = {
    { "extrude", k_extrude_keys, parse_extrude, run_extrude, true, true, "select faces, edges or vertices to extrude (pass them in the call)" },
    { "extrude_individual", k_offset_keys, parse_offset, run_extrude_individual, true, true, "it extrudes faces: pass \"faces\"" },
    { "inset", k_inset_keys, parse_inset, run_inset, true, true, "it insets faces: pass \"faces\"" },
    { "delete", k_delete_keys, parse_delete, run_delete, true, true, "nothing of that domain is selected: pass the indices" },
    { "bevel", k_bevel_keys, parse_bevel, run_bevel, false, true,
      "pass \"edges\" (edges between two faces) or, with params.vertices true, \"verts\"" },
    { "loopcut", k_loopcut_keys, parse_loopcut, run_loopcut, false, false,
      "the edge has no ring of quads to cut: give params.edge, an edge of a quad" },
    { "subdivide", k_subdivide_keys, parse_subdivide, run_subdivide, true, true, "no edge is selected: pass \"edges\" or \"faces\"" },
    { "bridge", k_bridge_keys, parse_bridge, run_bridge, false, true,
      "it needs two edge loops (or two separate groups of faces) selected: pass their \"edges\" or \"faces\"" },
    { "fill", NULL, NULL, run_fill, false, true, "select the vertices of the hole, or two or more edges, that have no face yet" },
    { "grid_fill", k_grid_keys, parse_grid, run_grid_fill, false, true,
      "it needs the closed border of a hole, with an even number of vertices (4 or more): pass its \"edges\"" },
    { "dissolve", k_dissolve_keys, parse_dissolve, run_dissolve, true, true,
      "nothing there can be dissolved: pass inner vertices, edges between two faces or neighbor faces" },
    { "merge_by_distance", k_merge_keys, parse_merge, run_merge, false, true,
      "no selected vertices closer than params.distance (mesh_select {\"all\": true} selects the whole mesh)" },
    { "spin", k_spin_keys, parse_spin, run_spin, false, true, "select what turns (vertices, edges or faces: pass them in the call)" },
    { "bisect", k_bisect_keys, parse_bisect, run_bisect, false, true,
      "the plane crosses nothing selected (mesh_select {\"all\": true} selects the whole mesh)" },
    { "recalc_normals", k_recalc_keys, parse_recalc, run_recalc, false, true,
      "the selected faces already face that way, or none is selected (mesh_select {\"all\": true})" },
    { "flip", NULL, NULL, run_flip, false, true, "no face is selected: pass \"faces\"" },
    { "triangulate", NULL, NULL, run_triangulate, false, true, "no quad or n-gon is selected: pass \"faces\"" },
    { "poke", k_offset_keys, parse_offset, run_poke, false, true, "no face is selected: pass \"faces\"" },
};
#define OP_COUNT ((int)(sizeof k_ops / sizeof k_ops[0]))

// --- What was made ------------------------------------------------------------------------------------------------------
// "created": the vertices at places no old vertex was, and the faces whose corners no old face had (new or reshaped),
// as indices of the mesh now. With the old vertex indices kept, vertices are told apart by index; else by position.

// A face as the set of its corners (any order and winding).
static uint64_t face_key(const uint32_t* loops, uint32_t n, const vec3* co, bool by_index) {
    uint64_t h = mix(n);
    for (uint32_t i = 0; i < n; i++) h += mix(by_index ? loops[i] : pos_key(co[loops[i]]));
    return h;
}

// Takes one unused key equal to k out of the sorted list; false when there is none left.
static bool take(Key* list, uint32_t n, uint64_t k) {
    uint32_t lo = lower_key(list, n, k);
    if (lo >= n || list[lo].k != k) return false;
    // the first of the run counts how many of the run are taken
    uint32_t at = lo + list[lo].used;
    if (at >= n || list[at].k != k) return false;
    list[lo].used++;
    return true;
}

typedef struct Created {
    uint32_t v[OP_LIST_MAX], f[OP_LIST_MAX];
    uint32_t nv, nf; // all of them (the lists hold the first OP_LIST_MAX)
} Created;

static bool find_created(const McpMeshKeep* k, const Mesh* m, bool verts_kept, Created* out) {
    out->nv = out->nf = 0;
    uint32_t cap = k->vert_count > k->face_count ? k->vert_count : k->face_count;
    Key* old = malloc(sizeof *old * (cap ? cap : 1));
    if (!old) return false;
    if (verts_kept) {
        for (uint32_t v = k->vert_count; v < m->vert_count; v++, out->nv++)
            if (out->nv < OP_LIST_MAX) out->v[out->nv] = v;
    } else {
        for (uint32_t v = 0; v < k->vert_count; v++) old[v] = (Key){ pos_key(k->co[v]), v, 0 };
        qsort(old, k->vert_count, sizeof *old, cmp_key);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (take(old, k->vert_count, pos_key(m->co[v]))) continue;
            if (out->nv < OP_LIST_MAX) out->v[out->nv] = v;
            out->nv++;
        }
    }
    for (uint32_t f = 0; f < k->face_count; f++)
        old[f] = (Key){ face_key(k->loops + k->face_start[f], k->face_size[f], k->co, verts_kept), f, 0 };
    qsort(old, k->face_count, sizeof *old, cmp_key);
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (take(old, k->face_count, face_key(m->loops + m->face_start[f], m->face_size[f], m->co, verts_kept))) continue;
        if (out->nf < OP_LIST_MAX) out->f[out->nf] = f;
        out->nf++;
    }
    free(old);
    return true;
}

static void jw_created(JsonWriter* w, const Created* cr) {
    jw_key(w, "created");
    jw_obj_begin(w);
    jw_indices(w, "verts", cr->v, cr->nv < OP_LIST_MAX ? cr->nv : OP_LIST_MAX);
    jw_indices(w, "faces", cr->f, cr->nf < OP_LIST_MAX ? cr->nf : OP_LIST_MAX);
    if (cr->nv > OP_LIST_MAX || cr->nf > OP_LIST_MAX) jw_kbool(w, "truncated", true);
    jw_obj_end(w);
}

// What got worse in the mesh with this operator (open borders are normal in a model: not a warning).
static void jw_op_warnings(JsonWriter* w, const McpMeshMeasure* a, const McpMeshMeasure* b, uint32_t lost_weights) {
    bool nm = b->nonmanifold_edges > a->nonmanifold_edges, fl = b->flipped_edges > a->flipped_edges,
         dg = b->degenerate_faces > a->degenerate_faces;
    if (!nm && !fl && !dg && !lost_weights) return;
    jw_key(w, "warnings");
    jw_obj_begin(w);
    if (nm) jw_kint(w, "nonmanifold_edges", b->nonmanifold_edges);
    if (fl) jw_kint(w, "flipped_edges", b->flipped_edges);
    if (dg) jw_kint(w, "degenerate_faces", b->degenerate_faces);
    if (lost_weights) jw_kint(w, "lost_bevel_weights", lost_weights);
    jw_obj_end(w);
}

// --- mesh_op ------------------------------------------------------------------------------------------------------------

// Puts the mesh back as the snapshot has it and answers the error. Without memory to restore, the call says what was
// left, with its undo step (rule 1 of mcp_tool_util.h: a change never goes without one).
static void put_back(McpCall* c, Mesh* m, const MeshSnap* snap, uint32_t topo, const char* why) {
    if (mesh_snap_restore(m, snap) < 0) {
        c->changed = true;
        mcp_printf(c, "{\"warnings\":{\"not_restored\":true},\"error\":\"out of memory putting the mesh back: call undo\"}");
        return;
    }
    m->overlay_dirty = true;
    mcp_fail(c, "%s", why);
    if (m->topo_stamp != topo) mcp_printf(c, " (nothing changed, but the mesh is at topo %u now)", m->topo_stamp);
}

// The list asked selects more than itself: refused unless allow_implied. False after the error text is in why.
static bool check_implied(const Mesh* m, const OpDef* op, const SelArgs* sel, char* why, size_t cap) {
    bool faces = sel->domain == SEL_FACES;
    if (!faces && !(sel->domain == SEL_EDGES && op->strict_edges)) return true;
    uint32_t extra[MCP_WARN_LIST_MAX];
    uint32_t n = faces ? mcp_mesh_implied_faces(m, sel->v, sel->n, extra, MCP_WARN_LIST_MAX)
                       : implied_edges(m, sel->v, sel->n, extra, MCP_WARN_LIST_MAX);
    if (!n) return true;
    char list[200] = "";
    for (uint32_t i = 0; i < n && i < MCP_WARN_LIST_MAX; i++)
        snprintf(list + strlen(list), sizeof list - strlen(list), "%s%u", i ? "," : "", extra[i]);
    snprintf(why, cap,
             "the selection lives on the vertices: selecting these %s also selects %u more (%s%s) and \"%s\" would act on them too. "
             "Run it on fewer %s per call, or pass \"allow_implied\": true",
             faces ? "faces" : "edges", n, list, n > MCP_WARN_LIST_MAX ? ",..." : "", op->name, faces ? "faces" : "edges");
    return false;
}

static void op_apply(McpCall* c, const OpDef* op, const SelArgs* sel, const OpParams* params, bool allow_implied, int obj, int mi) {
    Scene* s = c->host->scene;
    Mesh* m = &s->meshes[mi];
    OpRun* r = calloc(1, sizeof *r);
    Created* created = malloc(sizeof *created);
    MeshSnap* snap = mesh_snap_capture(m, NULL);
    McpMeshKeep keep;
    bool kept = mcp_mesh_keep_take(m, &keep);
    McpMeshMeasure before, after;
    if (!r || !created || !snap || !kept || !mcp_mesh_measure(m, NULL, &before)) {
        mcp_fail(c, "out of memory: nothing was changed");
        goto done;
    }
    uint32_t topo = m->topo_stamp, edges_before = m->edge_count + m->loose_count;
    apply_selection(m, sel, MCP_SEL_SET);
    char why[700] = "";
    if (!allow_implied && !check_implied(m, op, sel, why, sizeof why)) {
        put_back(c, m, snap, topo, why);
        goto done;
    }
    r->m = m;
    r->sel = sel;
    r->p = *params;
    uint32_t made = op->run(r);
    // an operator may count work it did not do (a loop cut with no ring of quads): the mesh itself says
    if (made && m->vert_count == keep.vert_count && m->face_count == keep.face_count && m->loop_count == keep.loop_count &&
        m->edge_count + m->loose_count == edges_before) {
        bool vk = false, fk = false;
        mcp_mesh_keep_compare(&keep, m, &vk, &fk);
        if (vk && fk) made = 0;
    }
    if (made && g_mcp_meshop_fault) g_mcp_meshop_fault(m);
    if (!made) {
        snprintf(why, sizeof why, "\"%s\" changed nothing: %s", op->name, r->why[0] ? r->why : op->hint);
        put_back(c, m, snap, topo, why);
        goto done;
    }
    char broken[200] = "";
    if (!mcp_mesh_check(m, broken, sizeof broken)) {
        snprintf(why, sizeof why,
                 "\"%s\" made a broken mesh (%s), a bug of the operator: the mesh was put back as it was. Try other parameters or another way",
                 op->name, broken);
        put_back(c, m, snap, topo, why);
        goto done;
    }
    // from here on the call succeeds
    m->overlay_dirty = true;
    scene_evaluate(s, -1);
    m = &s->meshes[mi];
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "mesh_op %s %s", op->name, s->objects[obj].name);
    bool verts_kept = false, faces_kept = false;
    mcp_mesh_keep_compare(&keep, m, &verts_kept, &faces_kept);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "op", op->name);
    jw_kint(&w, "made", made);
    jw_kint(&w, "topo", m->topo_stamp);
    jw_total(&w, "total", m->vert_count, m->edge_count + m->loose_count, m->face_count);
    jw_key(&w, "stable");
    jw_obj_begin(&w);
    jw_kbool(&w, "verts", verts_kept);
    jw_kbool(&w, "faces", faces_kept);
    jw_obj_end(&w);
    if (find_created(&keep, m, verts_kept, created)) jw_created(&w, created);
    mcp_jw_selected(&w, m);
    mcp_jw_shared_with(&w, s, mi, obj);
    if (mcp_mesh_measure(m, NULL, &after)) jw_op_warnings(&w, &before, &after, r->lost_weights);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
done:
    mcp_mesh_keep_free(&keep);
    mesh_snap_free(snap);
    free(created);
    free(r);
}

static int t_mesh_op(McpCall* c) {
    static const char* const keys[] = { "object", "op", "verts", "edges", "faces", "allow_implied", "topo", "params", NULL };
    if (!known_keys(c, c->args, "mesh_op", keys)) return MCP_DONE;
    int obj, mi;
    Mesh* m = mcp_need_mesh(c, "object", true, &obj, &mi);
    if (!m || mcp_topo_check(c, m)) return MCP_DONE;
    const char* name = mcp_arg_str(c, "op", "");
    const OpDef* op = NULL;
    for (int i = 0; i < OP_COUNT; i++)
        if (strcmp(k_ops[i].name, name) == 0) op = &k_ops[i];
    if (!op) {
        char list[400] = "";
        for (int i = 0; i < OP_COUNT; i++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", k_ops[i].name);
        return mcp_fail(c, "unknown \"op\" \"%s\". The operations:%s", name, list);
    }
    bool allow = false;
    if (!arg_flag(c, "allow_implied", false, &allow)) return MCP_DONE;
    static const JsonValue empty = { .type = JSON_OBJECT };
    const JsonValue* params = mcp_arg(c, "params");
    if (params && params->type != JSON_OBJECT) return mcp_fail(c, "\"params\" is an object with the operation's settings");
    SelArgs sel = { 0 };
    if (!read_selection(c, m, &sel)) return MCP_DONE;
    if (sel.domain && !op->takes_list) {
        free(sel.v);
        return mcp_fail(c, "\"%s\" takes no list of elements: %s", op->name, op->hint);
    }
    if (sel.domain && !sel.n) {
        free(sel.v);
        return mcp_fail(c, "the list is empty: give the indices, or leave it out to use the current selection");
    }
    OpParams p;
    memset(&p, 0, sizeof p);
    const JsonValue* top = c->args;
    c->args = params ? params : &empty; // the parsers read the operation's own arguments
    char where[80];
    snprintf(where, sizeof where, "the params of \"%s\"", op->name);
    bool ok = known_keys(c, c->args, where, op->keys ? op->keys : k_no_keys) && (!op->parse || op->parse(c, m, &sel, &p));
    c->args = top;
    if (ok) op_apply(c, op, &sel, &p, allow, obj, mi);
    free(sel.v);
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------------

static const McpToolInfo k_meshop_tools[] = {
    { "mesh_select", "Select mesh elements",
      "Selects elements of a mesh object by index (what mesh_op uses when it gets no list). One of verts|edges|faces (get_mesh's indices) or "
      "all (true: everything, false: nothing). mode: set (default), add, remove. The selection lives on the vertices: a face or edge is selected "
      "when all its vertices are, so \"implied_faces\" / \"implied_edges\" list what got selected without being asked.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"verts\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},"
      "\"edges\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"faces\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},"
      "\"all\":{\"type\":\"boolean\"},\"mode\":{\"type\":\"string\",\"enum\":[\"set\",\"add\",\"remove\"]},\"topo\":{\"type\":\"integer\"}},"
      "\"required\":[\"object\"]}",
      true, false, false, t_mesh_select },
    { "mesh_op", "Mesh operation",
      "Runs one modeling operation on a mesh object (Blender's results), one undo step. verts|edges|faces select first (without a list: the "
      "current selection); allow_implied lets a faces/edges list also act on elements its vertices select. params per op (meters, mesh space): "
      "extrude {offset (along the faces' normal) | move [x,y,z]}; extrude_individual {offset}; inset {thickness, depth, individual}; "
      "delete {domain: verts|edges|faces}; bevel {offset, segments, profile 0..1, vertices, clamp_overlap} (an edges list bevels exactly "
      "those edges); loopcut {edge, cuts, slide -1..1} (takes no list); subdivide {cuts, smoothness}; bridge {cuts} (two edge loops or two "
      "groups of faces, which stay: delete them for a tube); fill; grid_fill {span, offset} (the closed border of a hole); dissolve {domain: "
      "verts|edges|faces|limited, angle}; merge_by_distance {distance}; spin {steps, angle (degrees), center, axis, dupli}; bisect {co, no, fill, "
      "clear_inner, clear_outer}; recalc_normals {inside}; flip; triangulate; poke {offset}. Mark sharp edges, seams and creases with "
      "set_mesh_data. Answer: made, topo, total, stable {verts, faces} (the old indices still name the same elements; "
      "edge indices are never kept: read them again), created {verts, faces} (new or reshaped, current indices), selected (what the "
      "operation left selected). A refused or failed operation changes nothing.",
      "{\"type\":\"object\",\"properties\":{\"object\":{\"type\":\"string\"},\"op\":{\"type\":\"string\",\"enum\":[\"extrude\",\"extrude_individual\","
      "\"inset\",\"delete\",\"bevel\",\"loopcut\",\"subdivide\",\"bridge\",\"fill\",\"grid_fill\","
      "\"dissolve\",\"merge_by_distance\",\"spin\",\"bisect\",\"recalc_normals\",\"flip\",\"triangulate\",\"poke\"]},"
      "\"verts\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"edges\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},"
      "\"faces\":{\"type\":\"array\",\"items\":{\"type\":\"integer\"}},\"allow_implied\":{\"type\":\"boolean\"},\"topo\":{\"type\":\"integer\"},"
      "\"params\":{\"type\":\"object\"}},\"required\":[\"object\",\"op\"]}",
      true, false, true, t_mesh_op },
};

McpToolTable mcp_tools_meshop_table(void) { return (McpToolTable){ k_meshop_tools, (int)(sizeof k_meshop_tools / sizeof k_meshop_tools[0]) }; }

// Loop selection: Blender's BMesh walkers (bmesh_walkers_impl) and the Select Loops operators, as mesh_select.h says.
#include "mesh_select.h"

#include "platform.h"

#include <stdlib.h>
#include <string.h>

#define NONE UINT32_MAX

// The BMesh view of the mesh the walkers need: the edge and face of each loop (corner), the loops around each edge
// (Blender's radial cycle; e->l is the last one added, the corner of the highest face), and per vertex its edges and
// face corners.
typedef struct Topo {
    const Mesh* m;
    uint32_t* le;     // per loop: its edge (from its vertex to the next corner's)
    uint32_t* lf;     // per loop: its face
    uint32_t* estart; // CSR edge -> loops, in loop order
    uint32_t* eloops;
    uint32_t* lpos;   // per loop: its place in its edge's list
    uint32_t* vval;   // per vertex: edges
    uint32_t* vfc;    // per vertex: face corners
} Topo;

static void topo_release(Topo* t) {
    free(t->le);
    free(t->lf);
    free(t->estart);
    free(t->eloops);
    free(t->lpos);
    free(t->vval);
    free(t->vfc);
    memset(t, 0, sizeof *t);
}

static bool topo_build_new(Topo* t, const Mesh* m) {
    memset(t, 0, sizeof *t);
    t->m = m;
    uint32_t L = m->loop_count, E = m->edge_count, V = m->vert_count;
    t->le = mesh_loop_edges(m);
    t->lf = mesh_loop_faces(m);
    t->estart = calloc((size_t)E + 1, sizeof *t->estart);
    t->eloops = malloc(sizeof *t->eloops * (L ? L : 1));
    t->lpos = malloc(sizeof *t->lpos * (L ? L : 1));
    t->vval = calloc(V ? V : 1, sizeof *t->vval);
    t->vfc = calloc(V ? V : 1, sizeof *t->vfc);
    if (!t->le || !t->lf || !t->estart || !t->eloops || !t->lpos || !t->vval || !t->vfc) {
        topo_release(t);
        return false;
    }
    for (uint32_t l = 0; l < L; l++) {
        if (t->le[l] != NONE) t->estart[t->le[l] + 1]++;
        t->vfc[m->loops[l]]++;
    }
    for (uint32_t e = 0; e < E; e++) t->estart[e + 1] += t->estart[e];
    uint32_t* at = malloc(sizeof *at * (E ? E : 1));
    if (!at) {
        topo_release(t);
        return false;
    }
    memcpy(at, t->estart, sizeof *at * E);
    for (uint32_t l = 0; l < L; l++) {
        uint32_t e = t->le[l];
        if (e == NONE) {
            t->lpos[l] = NONE;
            continue;
        }
        t->lpos[l] = at[e] - t->estart[e];
        t->eloops[at[e]++] = l;
    }
    free(at);
    for (uint32_t e = 0; e < E; e++) {
        t->vval[m->edges[e][0]]++;
        t->vval[m->edges[e][1]]++;
    }
    return true;
}

// The topology of the last mesh asked for, kept until it changes (topo_stamp and the counts): clicks on a huge mesh
// don't build it again. topo_free leaves it in the cache.
static Topo g_topo;
static const Mesh* g_topo_mesh;
static uint32_t g_topo_key[5];

static bool topo_build(Topo* t, const Mesh* m) {
    uint32_t key[5] = { m->topo_stamp, m->vert_count, m->loop_count, m->face_count, m->edge_count };
    if (g_topo_mesh != m || memcmp(key, g_topo_key, sizeof key) != 0 || !g_topo.le) {
        topo_release(&g_topo);
        g_topo_mesh = NULL;
        if (!topo_build_new(&g_topo, m)) return false;
        g_topo_mesh = m;
        memcpy(g_topo_key, key, sizeof key);
    }
    *t = g_topo;
    t->m = m;
    return true;
}

static void topo_free(Topo* t) { memset(t, 0, sizeof *t); }

void mesh_select_cache_free(void) {
    topo_release(&g_topo);
    g_topo_mesh = NULL;
}

static inline uint32_t e_count(const Topo* t, uint32_t e) { return t->estart[e + 1] - t->estart[e]; }
static inline bool e_boundary(const Topo* t, uint32_t e) { return e_count(t, e) == 1; }
static inline bool e_manifold(const Topo* t, uint32_t e) { return e_count(t, e) == 2; }
static inline uint32_t e_l(const Topo* t, uint32_t e) { return e_count(t, e) ? t->eloops[t->estart[e + 1] - 1] : NONE; }
static inline uint32_t l_v(const Topo* t, uint32_t l) { return t->m->loops[l]; }
static inline uint32_t f_len(const Topo* t, uint32_t f) { return t->m->face_size[f]; }
static inline uint32_t l_next(const Topo* t, uint32_t l) {
    uint32_t f = t->lf[l], s = t->m->face_start[f];
    return l + 1 < s + t->m->face_size[f] ? l + 1 : s;
}
static inline uint32_t l_prev(const Topo* t, uint32_t l) {
    uint32_t f = t->lf[l], s = t->m->face_start[f];
    return l > s ? l - 1 : s + t->m->face_size[f] - 1;
}
static inline uint32_t l_radial_next(const Topo* t, uint32_t l) {
    uint32_t e = t->le[l], n = e_count(t, e);
    return t->eloops[t->estart[e] + (t->lpos[l] + 1) % n];
}
static inline uint32_t e_other_vert(const Topo* t, uint32_t e, uint32_t v) {
    return t->m->edges[e][0] == v ? t->m->edges[e][1] : t->m->edges[e][0];
}
// BM_loop_other_edge_loop: the corner of the same face on the other edge at v.
static inline uint32_t l_other_edge_loop(const Topo* t, uint32_t l, uint32_t v) {
    return l_v(t, l) == v ? l_prev(t, l) : l_next(t, l);
}

// bm_edge_is_single: a boundary edge of an n-gon next to another boundary edge of it (a lone n-gon's rim).
static bool e_single(const Topo* t, uint32_t e) {
    if (!e_boundary(t, e)) return false;
    uint32_t l = e_l(t, e);
    return f_len(t, t->lf[l]) > 4 && (e_boundary(t, t->le[l_next(t, l)]) || e_boundary(t, t->le[l_prev(t, l)]));
}

// ---------------------------------------------------------------------------
// BMW_EDGELOOP
// ---------------------------------------------------------------------------

typedef struct LoopState {
    uint32_t cur, lastv;
    bool is_boundary, is_single;
    uint32_t f_hub; // NONE: no n-gon hub
} LoopState;

// One step from s; true with the next state in *next.
static bool edge_loop_step(const Topo* t, const LoopState* s, uint8_t* visit, LoopState* next) {
    uint32_t e = s->cur, l = e_l(t, e);
    if (l == NONE) return false;
    uint32_t v = e_other_vert(t, e, s->lastv), tot = t->vval[v];
    uint32_t guard = t->m->loop_count + 1;
    if (s->f_hub != NONE) { // around the n-gon: its next edge at v, at vertices of 3 edges
        if (tot != 3) return false;
        const Mesh* m = t->m;
        uint32_t fs = m->face_start[s->f_hub], fn = m->face_size[s->f_hub], lv = NONE;
        for (uint32_t i = 0; i < fn && lv == NONE; i++)
            if (m->loops[fs + i] == v) lv = fs + i;
        if (lv == NONE) return false;
        uint32_t nexte;
        if (l_v(t, l_prev(t, lv)) == s->lastv) nexte = t->le[lv];
        else if (l_v(t, l_next(t, lv)) == s->lastv) nexte = t->le[l_prev(t, lv)];
        else return false;
        if (nexte == NONE || visit[nexte] || e_boundary(t, nexte)) return false; // never onto a boundary edge
        *next = *s;
        next->cur = nexte;
        next->lastv = v;
        visit[nexte] = 1;
        return true;
    }
    if (!s->is_boundary) { // through vertices of 4 edges (2: inside an n-gon chain), to the opposite edge
        if (tot != 4 && tot != 2) return false;
        uint32_t opposite = tot / 2, i = 0;
        do {
            l = l_other_edge_loop(t, l, v);
            if (!e_manifold(t, t->le[l])) return false;
            l = l_radial_next(t, l);
        } while (++i != opposite);
    } else { // along the boundary, through vertices of more than 2 edges (a lone n-gon: of 2), not past corners
        if ((!s->is_single && tot > 2) || (s->is_single && tot == 2 && e_boundary(t, e))) {
            for (;;) { // the next boundary edge in the fan around v
                if (!guard--) return false;
                l = l_other_edge_loop(t, l, v);
                if (e_manifold(t, t->le[l])) l = l_radial_next(t, l);
                else if (e_boundary(t, t->le[l])) break;
                else return false;
            }
        }
        if (!s->is_single && e_single(t, t->le[l])) return false;
    }
    if (l == e_l(t, e) || visit[t->le[l]]) return false;
    *next = *s;
    next->cur = t->le[l];
    next->lastv = v;
    visit[t->le[l]] = 1;
    return true;
}

static uint32_t walk_edge_loop(const Topo* t, uint32_t e, uint8_t* visit, uint8_t* out) {
    const Mesh* m = t->m;
    uint32_t v1 = m->edges[e][0], v2 = m->edges[e][1];
    LoopState st = { e, v1, e_boundary(t, e), e_single(t, e), NONE };
    if (!st.is_boundary && ((t->vval[v1] == 3 && t->vfc[v1] == 3) || (t->vval[v2] == 3 && t->vfc[v2] == 3))) {
        // an n-gon on one side (5+ sides): walk around it
        uint32_t best = NONE, l0 = e_l(t, e);
        for (uint32_t k = 0, l = l0; l0 != NONE && k < e_count(t, e); k++, l = l_radial_next(t, l))
            if (best == NONE || f_len(t, best) < f_len(t, t->lf[l])) best = t->lf[l];
        st.f_hub = best != NONE && f_len(t, best) > 4 ? best : NONE;
    }
    memset(visit, 0, m->edge_count);
    visit[e] = 1;
    // Walk one way to the end, then from there all the way back (Blender's rewind)
    LoopState cur = st, last = st, nx;
    for (;;) {
        last = cur;
        if (!edge_loop_step(t, &cur, visit, &nx)) break;
        cur = nx;
    }
    last.lastv = e_other_vert(t, last.cur, last.lastv);
    memset(visit, 0, m->edge_count);
    visit[last.cur] = 1;
    uint32_t n = 0;
    cur = last;
    for (;;) {
        if (!out[cur.cur]) n++;
        out[cur.cur] = 1;
        if (!edge_loop_step(t, &cur, visit, &nx)) break;
        cur = nx;
    }
    return n;
}

// ---------------------------------------------------------------------------
// BMW_EDGERING: across quads (Blender 5.1 does not walk through n-gons: measured)
// ---------------------------------------------------------------------------

static inline bool ring_edge_ok(const Topo* t, uint32_t e) { return e != NONE && (e_boundary(t, e) || e_manifold(t, e)); }

static bool edge_ring_step(const Topo* t, uint32_t l, uint8_t* visit, uint32_t* next) {
    if (!ring_edge_ok(t, t->le[l])) return false;
    uint32_t n = l_next(t, l_next(t, l_radial_next(t, l)));             // across the face on the other side
    if (f_len(t, t->lf[n]) != 4 || !ring_edge_ok(t, t->le[n])) n = l_next(t, l_next(t, l)); // or this one
    if (f_len(t, t->lf[n]) == 4 && ring_edge_ok(t, t->le[n]) && !visit[t->le[n]]) {
        visit[t->le[n]] = 1;
        *next = n;
        return true;
    }
    return false;
}

static uint32_t walk_edge_ring(const Topo* t, uint32_t e, uint8_t* visit, uint8_t* out) {
    uint32_t l = e_l(t, e);
    if (l == NONE) {
        out[e] = 1;
        return 1;
    }
    memset(visit, 0, t->m->edge_count);
    visit[e] = 1;
    uint32_t cur = l, last = l, nx;
    for (;;) {
        last = cur;
        if (!edge_ring_step(t, cur, visit, &nx)) break;
        cur = nx;
    }
    if (f_len(t, t->lf[last]) != 4) last = l_radial_next(t, last);
    memset(visit, 0, t->m->edge_count);
    visit[t->le[last]] = 1;
    uint32_t n = 0;
    cur = last;
    for (;;) {
        if (!out[t->le[cur]]) n++;
        out[t->le[cur]] = 1;
        if (!edge_ring_step(t, cur, visit, &nx)) break;
        cur = nx;
    }
    return n;
}

// ---------------------------------------------------------------------------
// BMW_FACELOOP: across quads, from each face to the one past its opposite edge
// ---------------------------------------------------------------------------

static uint32_t walk_face_loop(const Topo* t, uint32_t e, uint8_t* fvisit, uint8_t* out) {
    const Mesh* m = t->m;
    if (!e_count(t, e)) return 0;
    memset(fvisit, 0, m->face_count);
    uint32_t n = 0;
    for (uint32_t k = 0, l0 = e_l(t, e), l = l0; k < e_count(t, e) && k < 2; k++, l = l_radial_next(t, l)) {
        if (!e_manifold(t, e) && k) break;
        // from the face of l, away from e
        uint32_t cur = l;
        for (;;) {
            uint32_t f = t->lf[cur];
            if (f_len(t, f) != 4 || fvisit[f]) break;
            fvisit[f] = 1;
            if (!out[f]) n++;
            out[f] = 1;
            uint32_t opp = l_next(t, l_next(t, cur));
            if (!e_manifold(t, t->le[opp])) break;
            cur = l_radial_next(t, opp);
        }
    }
    return n;
}

// ---------------------------------------------------------------------------
// BMW_EDGEBOUNDARY: the boundary edges joined at their vertices
// ---------------------------------------------------------------------------

static uint32_t walk_boundary(const Topo* t, uint32_t e, uint8_t* out) {
    const Mesh* m = t->m;
    if (!e_boundary(t, e)) {
        out[e] = 1;
        return 1;
    }
    // per vertex its boundary edges (CSR), then a flood over them
    uint32_t V = m->vert_count, E = m->edge_count;
    uint32_t* vs = calloc((size_t)V + 1, sizeof *vs);
    uint32_t* ve = malloc(sizeof *ve * (2 * (size_t)E + 1));
    uint32_t* stack = malloc(sizeof *stack * ((size_t)E + 1));
    uint8_t* seen = calloc(E ? E : 1, 1);
    uint32_t n = 0;
    if (vs && ve && stack && seen) {
        for (uint32_t k = 0; k < E; k++)
            if (e_boundary(t, k)) vs[m->edges[k][0] + 1]++, vs[m->edges[k][1] + 1]++;
        for (uint32_t v = 0; v < V; v++) vs[v + 1] += vs[v];
        uint32_t* at = malloc(sizeof *at * (V ? V : 1));
        if (at) {
            memcpy(at, vs, sizeof *at * V);
            for (uint32_t k = 0; k < E; k++)
                if (e_boundary(t, k)) ve[at[m->edges[k][0]]++] = k, ve[at[m->edges[k][1]]++] = k;
            free(at);
            uint32_t top = 0;
            stack[top++] = e;
            seen[e] = 1;
            while (top) {
                uint32_t c = stack[--top];
                if (!out[c]) n++;
                out[c] = 1;
                for (int s = 0; s < 2; s++) {
                    uint32_t v = m->edges[c][s];
                    for (uint32_t i = vs[v]; i < vs[v + 1]; i++)
                        if (!seen[ve[i]]) seen[ve[i]] = 1, stack[top++] = ve[i];
                }
            }
        }
    }
    free(vs);
    free(ve);
    free(stack);
    free(seen);
    return n;
}

// ---------------------------------------------------------------------------
// Public walks and operators
// ---------------------------------------------------------------------------

typedef enum WalkKind { WALK_LOOP, WALK_RING, WALK_FACES, WALK_BOUNDARY } WalkKind;

static uint32_t walk(const Mesh* m, uint32_t e, WalkKind kind, uint8_t* out) {
    if (e >= m->edge_count) return 0;
    Topo t;
    if (!topo_build(&t, m)) return 0;
    uint8_t* visit = calloc((m->edge_count > m->face_count ? m->edge_count : m->face_count) + 1, 1);
    uint32_t n = 0;
    if (visit) {
        switch (kind) {
        case WALK_LOOP: n = walk_edge_loop(&t, e, visit, out); break;
        case WALK_RING: n = walk_edge_ring(&t, e, visit, out); break;
        case WALK_FACES: n = walk_face_loop(&t, e, visit, out); break;
        case WALK_BOUNDARY: n = walk_boundary(&t, e, out); break;
        }
    }
    free(visit);
    topo_free(&t);
    return n;
}

uint32_t mesh_walk_edge_loop(const Mesh* m, uint32_t e, uint8_t* out) { return walk(m, e, WALK_LOOP, out); }
uint32_t mesh_walk_edge_ring(const Mesh* m, uint32_t e, uint8_t* out) { return walk(m, e, WALK_RING, out); }
uint32_t mesh_walk_face_loop(const Mesh* m, uint32_t e, uint8_t* out) { return walk(m, e, WALK_FACES, out); }
uint32_t mesh_walk_boundary(const Mesh* m, uint32_t e, uint8_t* out) { return walk(m, e, WALK_BOUNDARY, out); }

static void set_edges(Mesh* m, const uint8_t* edges, bool select) {
    for (uint32_t e = 0; e < m->edge_count; e++)
        if (edges[e]) m->vsel[m->edges[e][0]] = m->vsel[m->edges[e][1]] = select;
    m->overlay_dirty = true;
}

// How many of the marked edges are not selected (select) or are (deselect).
static uint32_t edges_not_in_state(const Mesh* m, const uint8_t* edges, bool select) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++)
        if (edges[e] && mesh_edge_selected(m, e) != select) n++;
    return n;
}

// Alt+click on a loose edge (Blender's wire loop): the chain of loose edges through vertices with two of them.
static bool loose_loop_click(Mesh* m, uint32_t li, LoopSelectOp op) {
    bool select = op != LOOPSEL_DESELECT && !(op == LOOPSEL_TOGGLE && mesh_edge_selected(m, m->edge_count + li));
    uint32_t* deg = calloc(m->vert_count + 1, sizeof *deg);
    uint8_t* mark = calloc(m->loose_count + 1, 1);
    if (!deg || !mark) {
        free(deg);
        free(mark);
        return false;
    }
    for (uint32_t e = 0; e < m->loose_count; e++)
        for (int k = 0; k < 2; k++)
            if (m->loose[e][k] < m->vert_count) deg[m->loose[e][k]]++;
    for (uint32_t e = 0; e < m->edge_count; e++) deg[m->edges[e][0]] += 8, deg[m->edges[e][1]] += 8; // faces stop it
    mark[li] = 1;
    for (int side = 0; side < 2; side++) { // walk each way while the vertex has exactly two loose edges
        uint32_t cur = li, v = m->loose[li][side];
        while (v < m->vert_count && deg[v] == 2) {
            uint32_t nx = UINT32_MAX;
            for (uint32_t e = 0; e < m->loose_count && nx == UINT32_MAX; e++)
                if (e != cur && (m->loose[e][0] == v || m->loose[e][1] == v)) nx = e;
            if (nx == UINT32_MAX || mark[nx]) break;
            mark[nx] = 1;
            v = m->loose[nx][0] == v ? m->loose[nx][1] : m->loose[nx][0];
            cur = nx;
        }
    }
    if (op == LOOPSEL_SET) mesh_select_all(m, false);
    for (uint32_t e = 0; e < m->loose_count; e++)
        if (mark[e] && m->loose[e][0] < m->vert_count && m->loose[e][1] < m->vert_count)
            m->vsel[m->loose[e][0]] = m->vsel[m->loose[e][1]] = select;
    free(deg);
    free(mark);
    m->overlay_dirty = true;
    return true;
}

bool mesh_select_loop_click(Mesh* m, uint32_t e, SelectMode mode, bool ring, LoopSelectOp op) {
    if (e >= m->edge_count && e - m->edge_count < m->loose_count) return loose_loop_click(m, e - m->edge_count, op);
    if (e >= m->edge_count) return false;
    // Blender's mouse_mesh_loop: a plain click replaces the selection; toggle adds, or removes from a selected edge
    bool select = true, clear = op == LOOPSEL_SET, cycle = true;
    if (op == LOOPSEL_DESELECT) select = false;
    else if (op == LOOPSEL_TOGGLE && mesh_edge_selected(m, e)) {
        select = false;
        cycle = false;
    }
    size_t cap = (m->edge_count > m->face_count ? m->edge_count : m->face_count) + 1;
    uint8_t* mark = calloc(cap, 1);
    if (!mark) return false;
    if (mode == SELECT_FACE) {
        mesh_walk_face_loop(m, e, mark);
        if (clear) mesh_select_all(m, false);
        for (uint32_t f = 0; f < m->face_count; f++)
            if (mark[f]) mesh_select_face(m, f, select);
    } else if (ring) {
        mesh_walk_edge_ring(m, e, mark);
        if (clear) mesh_select_all(m, false);
        set_edges(m, mark, select);
    } else {
        mesh_walk_edge_loop(m, e, mark);
        Topo t;
        if (cycle && topo_build(&t, m)) {
            // Clicking a boundary edge whose loop is all selected selects the whole boundary, and the next click the
            // loop again (Blender cycles BMW_EDGELOOP / BMW_EDGEBOUNDARY)
            if (e_boundary(&t, e) && edges_not_in_state(m, mark, select) == 0) {
                uint8_t* b = calloc(cap, 1);
                if (b) {
                    mesh_walk_boundary(m, e, b);
                    if (edges_not_in_state(m, b, select) != 0) {
                        memcpy(mark, b, cap);
                    }
                    free(b);
                }
            }
            topo_free(&t);
        }
        if (clear) mesh_select_all(m, false);
        set_edges(m, mark, select);
    }
    free(mark);
    m->overlay_dirty = true;
    return true;
}

uint32_t mesh_select_loops(Mesh* m, bool ring) {
    uint8_t* sel = calloc(m->edge_count + 1, 1);
    uint8_t* mark = calloc(m->edge_count + 1, 1);
    uint8_t* visit = calloc(m->edge_count + 1, 1);
    Topo t;
    uint32_t n = 0;
    if (sel && mark && visit && topo_build(&t, m)) {
        for (uint32_t e = 0; e < m->edge_count; e++) sel[e] = mesh_edge_selected(m, e);
        for (uint32_t e = 0; e < m->edge_count; e++) {
            if (!sel[e]) continue;
            if (ring) walk_edge_ring(&t, e, visit, mark);
            else walk_edge_loop(&t, e, visit, mark);
        }
        for (uint32_t e = 0; e < m->edge_count; e++) n += mark[e] && !sel[e];
        set_edges(m, mark, true);
        topo_free(&t);
    }
    free(sel);
    free(mark);
    free(visit);
    return n;
}

// Blender's loop_find_region: the faces reached from face f without crossing a selected edge (sel) nor entering a
// face already taken (taken), all marked in visited. Returns how many, in region.
static uint32_t find_region(const Topo* t, uint32_t f0, const uint8_t* sel, const uint8_t* taken, uint8_t* visited,
                            uint32_t* stack, uint32_t* region) {
    const Mesh* m = t->m;
    uint32_t top = 0, n = 0;
    stack[top++] = f0;
    visited[f0] = 1;
    while (top) {
        uint32_t f = stack[--top];
        region[n++] = f;
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t e = t->le[m->face_start[f] + i];
            if (e == NONE || sel[e]) continue;
            for (uint32_t k = t->estart[e]; k < t->estart[e + 1]; k++) {
                uint32_t g = t->lf[t->eloops[k]];
                if (taken[g] || visited[g]) continue;
                visited[g] = 1;
                stack[top++] = g;
            }
        }
    }
    return n;
}

uint32_t mesh_select_loop_inner_region(Mesh* m, bool bigger) {
    uint32_t E = m->edge_count, F = m->face_count, count = 0;
    Topo t;
    if (!E || !F || !topo_build(&t, m)) return 0;
    uint8_t* sel = calloc(E, 1);
    uint8_t* tag = calloc(E, 1);
    uint8_t* taken = calloc(F, 1);
    uint8_t* visited = calloc(F, 1);
    uint32_t* order = malloc(sizeof *order * E);
    uint32_t* stack = malloc(sizeof *stack * F);
    uint32_t* best = malloc(sizeof *best * F);
    uint32_t* cand = malloc(sizeof *cand * F);
    if (sel && tag && taken && visited && order && stack && best && cand) {
        uint32_t ne = 0;
        for (uint32_t e = 0; e < E; e++)
            if ((sel[e] = tag[e] = mesh_edge_selected(m, e))) order[ne++] = e;
        // edges with more faces first (Blender sorts by the radial cycle's length); stable
        for (uint32_t i = 1; i < ne; i++) {
            uint32_t x = order[i], j = i;
            while (j > 0 && e_count(&t, order[j - 1]) < e_count(&t, x)) order[j] = order[j - 1], j--;
            order[j] = x;
        }
        for (uint32_t i = 0; i < ne; i++) {
            uint32_t e = order[i];
            if (!tag[e]) continue;
            uint32_t nbest = 0, have = 0, cnt = e_count(&t, e);
            for (uint32_t k = 0, l = e_l(&t, e); k < cnt; k++, l = l_radial_next(&t, l)) { // from e->l on
                uint32_t f = t.lf[l];
                if (visited[f]) continue;
                uint32_t c = find_region(&t, f, sel, taken, visited, stack, cand);
                if (!have || (bigger ? c >= nbest : c < nbest)) {
                    memcpy(best, cand, sizeof *best * c);
                    nbest = c;
                    have = 1;
                }
            }
            for (uint32_t j = 0; have && j < nbest; j++) {
                uint32_t f = best[j];
                taken[f] = 1;
                for (uint32_t q = 0; q < m->face_size[f]; q++) {
                    uint32_t fe = t.le[m->face_start[f] + q];
                    if (fe != NONE) tag[fe] = 0;
                }
            }
            count += have ? nbest : 0;
        }
        if (count) {
            mesh_select_all(m, false);
            for (uint32_t f = 0; f < F; f++)
                if (taken[f]) mesh_select_face(m, f, true);
        }
    }
    free(sel);
    free(tag);
    free(taken);
    free(visited);
    free(order);
    free(stack);
    free(best);
    free(cand);
    topo_free(&t);
    m->overlay_dirty = true;
    return count;
}

uint32_t mesh_select_boundary_loop(Mesh* m) {
    uint32_t E = m->edge_count, n = 0;
    Topo t;
    if (!E || !topo_build(&t, m)) return 0;
    uint8_t* fsel = calloc(m->face_count + 1, 1);
    uint8_t* mark = calloc(E, 1);
    if (fsel && mark) {
        for (uint32_t f = 0; f < m->face_count; f++) fsel[f] = mesh_face_selected(m, f);
        for (uint32_t e = 0; e < E; e++) { // some but not all of its faces selected, or the only face of a boundary
            uint32_t tot = e_count(&t, e), totsel = 0;
            for (uint32_t k = t.estart[e]; k < t.estart[e + 1]; k++) totsel += fsel[t.lf[t.eloops[k]]];
            if ((tot != totsel && totsel > 0) || (totsel == 1 && tot == 1)) mark[e] = 1, n++;
        }
        if (n) {
            mesh_select_all(m, false);
            set_edges(m, mark, true);
        }
    }
    free(fsel);
    free(mark);
    topo_free(&t);
    return n;
}

// ---------------------------------------------------------------------------
// Select Linked (L, Shift+L, Ctrl+L)
// ---------------------------------------------------------------------------

// Union-find over the pool (indices below 2^31): links by compare-and-swap, the larger root under the smaller.
typedef struct LinkJob {
    const Mesh* m;
    const Topo* t;
    volatile int32_t* parent;
    bool faces; // faces across the edges that are not seams; else vertices across the edges
    uint32_t n;
} LinkJob;

#define LINK_CHUNK 65536

static int32_t uf_root(volatile int32_t* p, int32_t x) {
    for (;;) {
        int32_t px = p[x];
        if (px == x) return x;
        int32_t gp = p[px];
        if (gp != px) tl_atomic_cas(&p[x], px, gp); // path halving
        x = gp;
    }
}

static void uf_link(volatile int32_t* p, int32_t a, int32_t b) {
    for (;;) {
        a = uf_root(p, a);
        b = uf_root(p, b);
        if (a == b) return;
        if (a < b) {
            int32_t s = a;
            a = b;
            b = s;
        }
        if (tl_atomic_cas(&p[a], a, b)) return;
    }
}

static void link_chunk(void* arg, int c) {
    LinkJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a = (uint32_t)c * LINK_CHUNK, b = a + LINK_CHUNK < j->n ? a + LINK_CHUNK : j->n;
    for (uint32_t i = a; i < b; i++) {
        if (j->faces) { // edge i: its faces, unless it is a seam
            if (mesh_edge_seam(m, i)) continue;
            const Topo* t = j->t;
            for (uint32_t k = t->estart[i] + 1; k < t->estart[i + 1]; k++)
                uf_link(j->parent, (int32_t)t->lf[t->eloops[t->estart[i]]], (int32_t)t->lf[t->eloops[k]]);
        } else if (i < m->edge_count) {
            uf_link(j->parent, (int32_t)m->edges[i][0], (int32_t)m->edges[i][1]);
        } else { // loose edges after the face edges
            const uint32_t* le = m->loose[i - m->edge_count];
            if (le[0] < m->vert_count && le[1] < m->vert_count) uf_link(j->parent, (int32_t)le[0], (int32_t)le[1]);
        }
    }
}

static void root_chunk(void* arg, int c) {
    LinkJob* j = arg;
    uint32_t n = j->faces ? j->m->face_count : j->m->vert_count;
    uint32_t a = (uint32_t)c * LINK_CHUNK, b = a + LINK_CHUNK < n ? a + LINK_CHUNK : n;
    for (uint32_t i = a; i < b; i++) j->parent[i] = uf_root(j->parent, (int32_t)i);
}

static void run_link(int tasks, void (*fn)(void*, int), void* arg) {
    if (tasks > 1) tl_parallel_for(tasks, fn, arg);
    else if (tasks == 1) fn(arg, 0);
}

// The parts: per vertex (or per face with seams) its part's smallest member. NULL without memory. *faces: by faces.
static int32_t* linked_parts(const Mesh* m, bool delimit_seams, bool* faces, Topo* t) {
    *faces = delimit_seams && mesh_seam_count(m) > 0 && m->face_count > 0;
    if (*faces && !topo_build(t, m)) return NULL;
    uint32_t n = *faces ? m->face_count : m->vert_count;
    int32_t* parent = malloc(sizeof *parent * (n ? n : 1));
    if (!parent) return NULL;
    for (uint32_t i = 0; i < n; i++) parent[i] = (int32_t)i;
    LinkJob j = { m, t, parent, *faces, *faces ? m->edge_count : m->edge_count + m->loose_count };
    run_link((int)((j.n + LINK_CHUNK - 1) / LINK_CHUNK), link_chunk, &j);
    run_link((int)((n + LINK_CHUNK - 1) / LINK_CHUNK), root_chunk, &j);
    return parent;
}

// Sets the selection of every vertex of the marked parts (mark: per part root).
static uint32_t linked_apply(Mesh* m, const int32_t* part, const uint8_t* mark, bool faces, bool value) {
    uint32_t changed = 0;
    if (faces) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!mark[part[f]]) continue;
            for (uint32_t k = 0, s = m->face_start[f]; k < m->face_size[f]; k++)
                if (m->vsel[m->loops[s + k]] != value) m->vsel[m->loops[s + k]] = value, changed++;
        }
    } else {
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (mark[part[v]] && m->vsel[v] != value) m->vsel[v] = value, changed++;
    }
    if (changed) m->overlay_dirty = true;
    return changed;
}

uint32_t mesh_select_linked(Mesh* m, bool delimit_seams) {
    bool faces;
    Topo t = { 0 };
    int32_t* part = linked_parts(m, delimit_seams, &faces, &t);
    uint32_t n = faces ? m->face_count : m->vert_count;
    uint8_t* mark = part ? calloc(n ? n : 1, 1) : NULL;
    uint32_t changed = 0;
    if (mark) {
        if (faces) { // the parts of the faces that touch the selection
            for (uint32_t f = 0; f < m->face_count; f++)
                for (uint32_t k = 0, s = m->face_start[f]; k < m->face_size[f] && !mark[part[f]]; k++)
                    if (m->vsel[m->loops[s + k]]) mark[part[f]] = 1;
        } else {
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (m->vsel[v]) mark[part[v]] = 1;
        }
        changed = linked_apply(m, part, mark, faces, true);
    }
    free(mark);
    free(part);
    topo_free(&t);
    return changed;
}

uint32_t mesh_select_linked_pick(Mesh* m, SelectMode mode, uint32_t element, bool deselect, bool delimit_seams) {
    uint32_t count = mode == SELECT_VERTEX ? m->vert_count : mode == SELECT_EDGE ? m->edge_count + m->loose_count : m->face_count;
    uint32_t ea = 0, eb = 0; // Edge mode: the edge's ends (loose edges after the face ones)
    if (mode == SELECT_EDGE && !mesh_edge_verts(m, element, &ea, &eb)) return 0;
    if (element >= count) return 0;
    bool faces;
    Topo t = { 0 };
    int32_t* part = linked_parts(m, delimit_seams, &faces, &t);
    uint32_t n = faces ? m->face_count : m->vert_count;
    uint8_t* mark = part ? calloc(n ? n : 1, 1) : NULL;
    uint32_t changed = 0;
    if (mark) {
        // The element's vertices (vertex parts) or faces (face parts)
        if (!faces) {
            if (mode == SELECT_VERTEX) mark[part[element]] = 1;
            else if (mode == SELECT_EDGE) mark[part[ea]] = 1;
            else mark[part[m->loops[m->face_start[element]]]] = 1;
        } else if (mode == SELECT_FACE) {
            mark[part[element]] = 1;
        } else {
            for (uint32_t f = 0; f < m->face_count; f++)
                for (uint32_t k = 0, s = m->face_start[f]; k < m->face_size[f]; k++) {
                    uint32_t v = m->loops[s + k];
                    bool hit = mode == SELECT_VERTEX ? v == element : (v == ea || v == eb);
                    if (hit) mark[part[f]] = 1;
                }
        }
        changed = linked_apply(m, part, mark, faces, !deselect);
    }
    free(mark);
    free(part);
    topo_free(&t);
    return changed;
}

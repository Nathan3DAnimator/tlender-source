// Dynamic topology (Blender's Dyntopo): the mesh becomes triangles; each dab splits the edges under the brush longer
// than the detail size and collapses the ones shorter than 0.4 of it. The mesh's face f is always the session's
// triangle f (the session's triangles alias the mesh's loops), and removed triangles and vertices are filled at once
// by the last ones, so the mesh stays compact and valid: at the stroke's end only its derived data are rebuilt.
// Each vertex keeps the list of its corners (corner_next / vert_corner, Blender's disk cycles).
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "platform.h"
#include "sculpt.h"
#include "sculpt_intern.h"

#define NONE UINT32_MAX
#define MAX_NB 64

// --- corner lists ---

static void link_corner(SculptSession* ss, uint32_t c) {
    uint32_t v = ss->tri[c / 3][c % 3];
    ss->corner_next[c] = ss->vert_corner[v];
    ss->vert_corner[v] = c;
}

static void unlink_corner(SculptSession* ss, uint32_t c) {
    uint32_t v = ss->tri[c / 3][c % 3];
    uint32_t* p = &ss->vert_corner[v];
    while (*p != NONE && *p != c) p = &ss->corner_next[*p];
    if (*p == c) *p = ss->corner_next[c];
    ss->corner_next[c] = NONE;
}

// The pointer that points at corner c (in its vertex's list)
static uint32_t* corner_ref(SculptSession* ss, uint32_t c) {
    uint32_t v = ss->tri[c / 3][c % 3];
    uint32_t* p = &ss->vert_corner[v];
    while (*p != NONE && *p != c) p = &ss->corner_next[*p];
    return *p == c ? p : NULL;
}

static void build_corner_lists(SculptSession* ss) {
    for (uint32_t v = 0; v < ss->m->vert_count; v++) ss->vert_corner[v] = NONE;
    for (uint32_t t = ss->tri_count; t-- > 0;)
        for (int k = 2; k >= 0; k--) link_corner(ss, 3 * t + (uint32_t)k);
}

// --- capacity ---

static bool reserve_tris(SculptSession* ss, uint32_t need) {
    if (need <= ss->tri_cap) return true;
    uint32_t cap = ss->tri_cap ? ss->tri_cap : 64;
    while (cap < need) cap *= 2;
    void* a = realloc(ss->tri_face, sizeof *ss->tri_face * cap);
    if (a) ss->tri_face = a;
    void* b = realloc(ss->tri_leaf, sizeof *ss->tri_leaf * cap);
    if (b) ss->tri_leaf = b;
    void* c = realloc(ss->tri_slot, sizeof *ss->tri_slot * cap);
    if (c) ss->tri_slot = c;
    void* d = realloc(ss->tri_nor, sizeof *ss->tri_nor * cap);
    if (d) ss->tri_nor = d;
    void* e = realloc(ss->corner_next, sizeof *ss->corner_next * 3 * cap);
    if (e) ss->corner_next = e;
    if (!a || !b || !c || !d || !e) return false;
    ss->tri_cap = cap;
    return true;
}

static bool reserve_verts(SculptSession* ss, uint32_t need) {
    if (need <= ss->vert_cap) return true;
    uint32_t cap = ss->vert_cap ? ss->vert_cap : 64;
    while (cap < need) cap *= 2;
    if (!sculpt_session_verts(ss, cap)) return false;
    void* p = realloc(ss->vert_corner, sizeof *ss->vert_corner * cap);
    if (!p) return false;
    ss->vert_corner = p;
    return true;
}

static void refresh_tri_alias(SculptSession* ss) {
    ss->tri = (uint32_t(*)[3])ss->m->loops;
    ss->tri_alias = true;
}

// --- leaf lists ---

static void leaf_add_tri(SculptSession* ss, uint32_t leaf, uint32_t t) {
    SculptNode* n = &ss->nodes[leaf];
    if (n->tri_count >= n->tri_cap) {
        uint32_t cap = n->tri_cap ? n->tri_cap * 2 : 64;
        uint32_t* p = realloc(n->tris, sizeof *p * cap);
        if (!p) return;
        n->tris = p;
        n->tri_cap = cap;
    }
    ss->tri_leaf[t] = leaf;
    ss->tri_slot[t] = n->tri_count;
    n->tris[n->tri_count++] = t;
    n->flags |= SNF_REBUILD | SNF_NORMALS | SNF_BOUNDS;
}

static void leaf_remove_tri(SculptSession* ss, uint32_t t) {
    uint32_t leaf = ss->tri_leaf[t];
    if (leaf >= (uint32_t)ss->node_count) return;
    SculptNode* n = &ss->nodes[leaf];
    uint32_t s = ss->tri_slot[t], last = n->tris[--n->tri_count];
    n->tris[s] = last;
    ss->tri_slot[last] = s;
    ss->tri_leaf[t] = NONE;
    n->flags |= SNF_REBUILD | SNF_NORMALS | SNF_BOUNDS;
}

static void leaf_add_vert(SculptSession* ss, uint32_t leaf, uint32_t v) {
    SculptNode* n = &ss->nodes[leaf];
    if (n->vert_count >= n->vert_cap) {
        uint32_t cap = n->vert_cap ? n->vert_cap * 2 : 64;
        uint32_t* p = realloc(n->verts, sizeof *p * cap);
        if (!p) return;
        n->verts = p;
        n->vert_cap = cap;
    }
    ss->vert_leaf[v] = leaf;
    ss->vert_slot[v] = n->vert_count;
    n->verts[n->vert_count++] = v;
}

static void leaf_remove_vert(SculptSession* ss, uint32_t v) {
    uint32_t leaf = ss->vert_leaf[v];
    if (leaf >= (uint32_t)ss->node_count) return;
    SculptNode* n = &ss->nodes[leaf];
    uint32_t s = ss->vert_slot[v], last = n->verts[--n->vert_count];
    n->verts[s] = last;
    ss->vert_slot[last] = s;
    ss->vert_leaf[v] = NONE;
}

// --- triangles and vertices of the mesh ---

static uint32_t new_tri(SculptSession* ss, uint32_t a, uint32_t b, uint32_t c, uint32_t like, uint32_t leaf) {
    Mesh* m = ss->m;
    uint32_t t = ss->tri_count;
    if (!reserve_tris(ss, t + 1)) return NONE;
    uint32_t v[3] = { a, b, c };
    mesh_add_face(m, v, 3); // appends loops, UVs, the face's attributes and the sculpt data
    refresh_tri_alias(ss);
    if (like != NONE) {
        if (m->face_mat) m->face_mat[t] = m->face_mat[like];
        if (m->fflag) m->fflag[t] = m->fflag[like];
        if (m->face_pick) m->face_pick[t] = m->face_pick[like];
        int32_t* fs = sculpt_fsets(m);
        if (fs) fs[t] = fs[like];
        uint8_t* h = sculpt_hide(m);
        if (h) h[t] = h[like];
    }
    ss->tri_face[t] = t;
    ss->tri_count = t + 1;
    for (int k = 0; k < 3; k++) link_corner(ss, 3 * t + (uint32_t)k);
    ss->tri_nor[t] = v3(0, 0, 0);
    leaf_add_tri(ss, leaf, t);
    return t;
}

static uint32_t new_vert(SculptSession* ss, vec3 p, uint32_t va, uint32_t vb, uint32_t leaf) {
    Mesh* m = ss->m;
    if (!reserve_verts(ss, m->vert_count + 1)) return NONE;
    uint32_t v = mesh_add_vert(m, p);
    m->vsel[v] = false;
    for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[v] = 0.5f * (m->vgroups[g].w[va] + m->vgroups[g].w[vb]);
    float* mask = sculpt_mask(m);
    if (mask) mask[v] = 0.5f * (mask[va] + mask[vb]);
    ss->vnor[v] = v3_norm(v3_add(ss->vnor[va], ss->vnor[vb]));
    ss->vflag[v] = 0;
    ss->vert_corner[v] = NONE;
    ss->orig_co[v] = p;
    ss->orig_no[v] = ss->vnor[v];
    ss->orig_mask[v] = mask ? mask[v] : 0.0f;
    ss->layer[v] = 0.0f;
    ss->vert_count = m->vert_count;
    leaf_add_vert(ss, leaf, v);
    return v;
}

// Removes triangle t: the last one takes its place (the mesh's face arrays too)
static void kill_tri(SculptSession* ss, uint32_t t) {
    Mesh* m = ss->m;
    for (int k = 0; k < 3; k++) unlink_corner(ss, 3 * t + (uint32_t)k);
    leaf_remove_tri(ss, t);
    uint32_t L = ss->tri_count - 1;
    if (t != L) {
        uint32_t* refs[3];
        for (int k = 0; k < 3; k++) refs[k] = corner_ref(ss, 3 * L + (uint32_t)k);
        memcpy(m->loops + 3 * t, m->loops + 3 * L, sizeof *m->loops * 3);
        if (m->uv) memcpy(m->uv + 3 * t, m->uv + 3 * L, sizeof *m->uv * 3);
        if (m->lflag) memcpy(m->lflag + 3 * t, m->lflag + 3 * L, 3);
        if (m->face_mat) m->face_mat[t] = m->face_mat[L];
        if (m->face_pick) m->face_pick[t] = m->face_pick[L];
        if (m->fflag) m->fflag[t] = m->fflag[L];
        int32_t* fs = sculpt_fsets(m);
        if (fs) fs[t] = fs[L];
        uint8_t* h = sculpt_hide(m);
        if (h) h[t] = h[L];
        for (int k = 0; k < 3; k++) {
            if (refs[k]) *refs[k] = 3 * t + (uint32_t)k;
            ss->corner_next[3 * t + k] = ss->corner_next[3 * L + k];
        }
        ss->tri_nor[t] = ss->tri_nor[L];
        uint32_t leaf = ss->tri_leaf[L];
        ss->tri_leaf[t] = leaf;
        ss->tri_slot[t] = ss->tri_slot[L];
        if (leaf < (uint32_t)ss->node_count) {
            ss->nodes[leaf].tris[ss->tri_slot[L]] = t;
            ss->nodes[leaf].flags |= SNF_REBUILD;
        }
    }
    m->face_count--;
    m->loop_count -= 3;
    if (m->sd) { // the sculpt data's counts follow the faces
        if (m->sd->fset && m->sd->fset_n == m->face_count + 1) m->sd->fset_n--;
        if (m->sd->hide && m->sd->hide_n == m->face_count + 1) m->sd->hide_n--;
    }
    ss->tri_count--;
}

// Removes vertex v (no triangle uses it any more): the last one takes its place
static void kill_vert(SculptSession* ss, uint32_t v) {
    Mesh* m = ss->m;
    leaf_remove_vert(ss, v);
    uint32_t L = m->vert_count - 1;
    if (v != L) {
        m->co[v] = m->co[L];
        m->vsel[v] = m->vsel[L];
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[v] = m->vgroups[g].w[L];
        float* mask = sculpt_mask(m);
        if (mask) mask[v] = mask[L];
        for (uint32_t c = ss->vert_corner[L]; c != NONE; c = ss->corner_next[c]) ss->tri[c / 3][c % 3] = v;
        ss->vert_corner[v] = ss->vert_corner[L];
        ss->vnor[v] = ss->vnor[L];
        ss->vflag[v] = ss->vflag[L];
        ss->orig_co[v] = ss->orig_co[L];
        ss->orig_no[v] = ss->orig_no[L];
        ss->orig_mask[v] = ss->orig_mask[L];
        ss->layer[v] = ss->layer[L];
        uint32_t leaf = ss->vert_leaf[L];
        ss->vert_leaf[v] = leaf;
        ss->vert_slot[v] = ss->vert_slot[L];
        if (leaf < (uint32_t)ss->node_count) ss->nodes[leaf].verts[ss->vert_slot[L]] = v;
    }
    m->vert_count--;
    if (m->sd && m->sd->mask && m->sd->mask_n == m->vert_count + 1) m->sd->mask_n--;
    ss->vert_count = m->vert_count;
}

// --- edges ---

static int corner_of(const SculptSession* ss, uint32_t t, uint32_t v) {
    for (int k = 0; k < 3; k++)
        if (ss->tri[t][k] == v) return k;
    return -1;
}

// The triangles of edge (a, b): the one with a -> b and the one with b -> a (NONE when missing)
static void edge_tris(const SculptSession* ss, uint32_t a, uint32_t b, uint32_t* t_ab, uint32_t* t_ba, int* count) {
    *t_ab = *t_ba = NONE;
    *count = 0;
    for (uint32_t c = ss->vert_corner[a]; c != NONE; c = ss->corner_next[c]) {
        uint32_t t = c / 3, k = c % 3;
        if (ss->tri[t][(k + 1) % 3] == b) *t_ab = t, (*count)++;
        else if (ss->tri[t][(k + 2) % 3] == b) *t_ba = t, (*count)++;
    }
}

static bool vert_boundary(const SculptSession* ss, uint32_t v) {
    // an edge of v with one triangle
    uint32_t nb[MAX_NB], n = 0;
    for (uint32_t c = ss->vert_corner[v]; c != NONE; c = ss->corner_next[c]) {
        uint32_t t = c / 3, k = c % 3;
        uint32_t o[2] = { ss->tri[t][(k + 1) % 3], ss->tri[t][(k + 2) % 3] };
        for (int i = 0; i < 2; i++) {
            uint32_t q = 0;
            while (q < n && nb[q] != o[i]) q++;
            if (q < n) nb[q] = NONE; // seen twice: interior
            else if (n < MAX_NB) nb[n++] = o[i];
        }
    }
    for (uint32_t q = 0; q < n; q++)
        if (nb[q] != NONE) return true;
    return false;
}

static void split_edge(SculptSession* ss, uint32_t a, uint32_t b) {
    uint32_t t1, t2;
    int cnt;
    edge_tris(ss, a, b, &t1, &t2, &cnt);
    if (cnt == 0 || cnt > 2) return;
    uint32_t base = t1 != NONE ? t1 : t2;
    uint32_t leaf = ss->tri_leaf[base];
    if (leaf >= (uint32_t)ss->node_count) return;
    vec3 p = v3_scale(v3_add(ss->m->co[a], ss->m->co[b]), 0.5f);
    uint32_t mv = new_vert(ss, p, a, b, leaf);
    if (mv == NONE) return;
    if (cnt == 1) ss->vflag[mv] |= SVF_BOUNDARY;
    // t1 = (a, b, c): becomes (a, m, c) and (m, b, c); t2 = (b, a, d): (b, m, d) and (m, a, d)
    uint32_t pair[2] = { t1, t2 };
    for (int s = 0; s < 2; s++) {
        uint32_t t = pair[s];
        if (t == NONE) continue;
        uint32_t x = s == 0 ? a : b, y = s == 0 ? b : a;
        int kx = corner_of(ss, t, x);
        if (kx < 0) continue;
        uint32_t ky = (uint32_t)(kx + 1) % 3, kz = (uint32_t)(kx + 2) % 3;
        uint32_t z = ss->tri[t][kz];
        if (ss->tri[t][ky] != y) continue;
        // the corner at y moves to m
        float uvy[2] = { 0, 0 }, uvx[2] = { 0, 0 }, uvz[2] = { 0, 0 };
        if (ss->m->uv) {
            memcpy(uvx, ss->m->uv[3 * t + (uint32_t)kx], sizeof uvx);
            memcpy(uvy, ss->m->uv[3 * t + ky], sizeof uvy);
            memcpy(uvz, ss->m->uv[3 * t + kz], sizeof uvz);
        }
        unlink_corner(ss, 3 * t + ky);
        ss->tri[t][ky] = mv;
        link_corner(ss, 3 * t + ky);
        float uvm[2] = { 0.5f * (uvx[0] + uvy[0]), 0.5f * (uvx[1] + uvy[1]) };
        if (ss->m->uv) memcpy(ss->m->uv[3 * t + ky], uvm, sizeof uvm);
        uint32_t nt = new_tri(ss, mv, y, z, t, leaf);
        if (nt != NONE && ss->m->uv) {
            memcpy(ss->m->uv[3 * nt], uvm, sizeof uvm);
            memcpy(ss->m->uv[3 * nt + 1], uvy, sizeof uvy);
            memcpy(ss->m->uv[3 * nt + 2], uvz, sizeof uvz);
        }
        ss->nodes[ss->tri_leaf[t]].flags |= SNF_REBUILD | SNF_NORMALS | SNF_BOUNDS;
    }
    ss->topo_dirty = true;
}

// Collapses edge (a, b) into its midpoint when the topology stays manifold (Blender's link condition) and no
// triangle around it flips. Returns true when done.
static bool collapse_edge(SculptSession* ss, uint32_t a, uint32_t b) {
    if (a == b) return false;
    uint32_t t1, t2;
    int cnt;
    edge_tris(ss, a, b, &t1, &t2, &cnt);
    if (cnt != 2) return false;                                         // boundary edges stay (the outline keeps)
    if ((ss->vflag[a] | ss->vflag[b]) & (SVF_BOUNDARY | SVF_HIDDEN)) return false;
    if (vert_boundary(ss, a) || vert_boundary(ss, b)) return false;
    // link condition: the common neighbors are exactly the two opposite vertices
    uint32_t na[MAX_NB], nbb[MAX_NB];
    uint32_t ka = sculpt_vert_neighbors(ss, a, na, MAX_NB), kb = sculpt_vert_neighbors(ss, b, nbb, MAX_NB);
    if (ka >= MAX_NB || kb >= MAX_NB || ka < 3 || kb < 3) return false;
    uint32_t common = 0;
    for (uint32_t i = 0; i < ka; i++)
        for (uint32_t j = 0; j < kb; j++) common += na[i] == nbb[j];
    if (common != 2) return false;
    const vec3* co = ss->m->co;
    vec3 p = v3_scale(v3_add(co[a], co[b]), 0.5f);
    // no flipped triangle around a or b (the ones that stay)
    uint32_t vs[2] = { a, b };
    for (int s = 0; s < 2; s++)
        for (uint32_t c = ss->vert_corner[vs[s]]; c != NONE; c = ss->corner_next[c]) {
            uint32_t t = c / 3, k = c % 3;
            if (t == t1 || t == t2) continue;
            vec3 q0 = co[ss->tri[t][0]], q1 = co[ss->tri[t][1]], q2 = co[ss->tri[t][2]];
            vec3 before = v3_cross(v3_sub(q1, q0), v3_sub(q2, q0));
            vec3 r[3] = { q0, q1, q2 };
            r[k] = p;
            vec3 after = v3_cross(v3_sub(r[1], r[0]), v3_sub(r[2], r[0]));
            if (v3_dot(before, after) <= 0.0f) return false;
        }
    float* mask = sculpt_mask(ss->m);
    ss->m->co[a] = p;
    if (mask) mask[a] = 0.5f * (mask[a] + mask[b]);
    ss->vnor[a] = v3_norm(v3_add(ss->vnor[a], ss->vnor[b]));
    uint32_t la = ss->vert_leaf[a];
    if (la < (uint32_t)ss->node_count) ss->nodes[la].flags |= SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
    // the shared triangles go (the larger index first: killing moves the last one into the gap)
    uint32_t hi = t1 > t2 ? t1 : t2, lo = t1 > t2 ? t2 : t1;
    kill_tri(ss, hi);
    kill_tri(ss, lo); // lo < hi: never the last one, still where it was
    // b's triangles go to a
    for (uint32_t c = ss->vert_corner[b], next; c != NONE; c = next) {
        next = ss->corner_next[c];
        uint32_t t = c / 3;
        ss->tri[t][c % 3] = a;
        ss->corner_next[c] = ss->vert_corner[a];
        ss->vert_corner[a] = c;
        uint32_t l = ss->tri_leaf[t];
        if (l < (uint32_t)ss->node_count) ss->nodes[l].flags |= SNF_REBUILD | SNF_NORMALS | SNF_BOUNDS;
    }
    ss->vert_corner[b] = NONE;
    kill_vert(ss, b);
    ss->topo_dirty = true;
    return true;
}

// --- a dab ---

typedef struct EdgeCand {
    float len;
    uint32_t a, b;
} EdgeCand;

static int cmp_long(const void* x, const void* y) {
    const EdgeCand *p = x, *q = y;
    if (p->len != q->len) return p->len > q->len ? -1 : 1;
    if (p->a != q->a) return p->a < q->a ? -1 : 1;
    return p->b < q->b ? -1 : (p->b > q->b);
}

static int cmp_short(const void* x, const void* y) { return -cmp_long(x, y); }

// Sorted candidates: the repeats (an edge seen from both of its triangles) dropped
static uint32_t unique_cands(EdgeCand* c, uint32_t n) {
    uint32_t w = 0;
    for (uint32_t i = 0; i < n; i++)
        if (!w || c[w - 1].a != c[i].a || c[w - 1].b != c[i].b) c[w++] = c[i];
    return w;
}

// The edges of the leaves' triangles inside the sphere, shorter (collapse) or longer (split) than the limit
static uint32_t gather(SculptSession* ss, const int* nodes, int nn, vec3 c, float r, float limit, bool longer,
                       EdgeCand** out, uint32_t* cap) {
    const vec3* co = ss->m->co;
    const uint8_t* hide = sculpt_hide(ss->m);
    float r2 = r * r, l2 = limit * limit;
    uint32_t n = 0;
    for (int i = 0; i < nn; i++) {
        const SculptNode* nd = &ss->nodes[nodes[i]];
        for (uint32_t k = 0; k < nd->tri_count; k++) {
            uint32_t t = nd->tris[k];
            if (hide && hide[t]) continue;
            for (int e = 0; e < 3; e++) {
                uint32_t a = ss->tri[t][e], b = ss->tri[t][(e + 1) % 3];
                if (a > b) {
                    uint32_t x = a;
                    a = b;
                    b = x;
                }
                vec3 d = v3_sub(co[b], co[a]);
                float len2 = v3_dot(d, d);
                if (longer ? len2 <= l2 : len2 >= l2) continue;
                vec3 mid = v3_scale(v3_add(co[a], co[b]), 0.5f);
                vec3 dm = v3_sub(mid, c);
                if (v3_dot(dm, dm) > r2) continue;
                if (n >= *cap) {
                    uint32_t nc = *cap ? *cap * 2 : 1024;
                    EdgeCand* p = realloc(*out, sizeof *p * nc);
                    if (!p) return n;
                    *out = p;
                    *cap = nc;
                }
                (*out)[n++] = (EdgeCand){ len2, a, b };
            }
        }
    }
    return n;
}

static int leaves_in(SculptSession* ss, vec3 c, float r, int** nodes) {
    int cap = 1024;
    *nodes = malloc(sizeof **nodes * (size_t)cap);
    if (!*nodes) return 0;
    int n = sculpt_nodes_in_sphere(ss, c, r, NULL, *nodes, cap);
    while (n > cap) {
        cap *= 4;
        int* p = realloc(*nodes, sizeof *p * (size_t)cap);
        if (!p) return 0;
        *nodes = p;
        n = sculpt_nodes_in_sphere(ss, c, r, NULL, *nodes, cap);
    }
    return n;
}

// A leaf grown well past the limit is split in two (its triangles by the median along its longest axis)
static void split_big_leaves(SculptSession* ss) {
    int count = ss->node_count;
    for (int i = 0; i < count; i++) {
        SculptNode* n = &ss->nodes[i];
        if (n->child >= 0 || n->tri_count <= ss->leaf_limit * 2) continue;
        if (ss->node_count + 2 > ss->node_cap) {
            int cap = ss->node_cap * 2 + 8;
            SculptNode* p = realloc(ss->nodes, sizeof *p * (size_t)cap);
            if (!p) return;
            ss->nodes = p;
            ss->node_cap = cap;
            n = &ss->nodes[i];
        }
        int ci[2] = { ss->node_count, ss->node_count + 1 };
        ss->node_count += 2;
        for (int c = 0; c < 2; c++) {
            SculptNode* ch = &ss->nodes[ci[c]];
            memset(ch, 0, sizeof *ch);
            ch->parent = i;
            ch->child = ch->child2 = -1;
            ch->draw_serial = ch->list_serial = 1;
            ch->flags = SNF_REBUILD | SNF_NORMALS | SNF_BOUNDS | SNF_REDRAW;
        }
        n = &ss->nodes[i];
        // the split: centroids along the longest axis of the leaf's bounds, at the middle
        vec3 d = v3_sub(n->bmax, n->bmin);
        int axis = d.x >= d.y && d.x >= d.z ? 0 : (d.y >= d.z ? 1 : 2);
        float mid = 0.5f * (v3_get(n->bmin, axis) + v3_get(n->bmax, axis));
        uint32_t* tris = n->tris;
        uint32_t tc = n->tri_count;
        uint32_t* verts = n->verts;
        uint32_t vc = n->vert_count;
        n->tris = NULL;
        n->verts = NULL;
        n->tri_count = n->tri_cap = n->vert_count = n->vert_cap = 0;
        n->child = ci[0];
        n->child2 = ci[1];
        free(n->dverts), free(n->dcolor), free(n->didx);
        n->dverts = n->dcolor = n->didx = NULL;
        n->dvert_count = n->didx_count = 0;
        n->dlists = 0;
        const vec3* co = ss->m->co;
        for (uint32_t k = 0; k < tc; k++) {
            uint32_t t = tris[k];
            float cen = (v3_get(co[ss->tri[t][0]], axis) + v3_get(co[ss->tri[t][1]], axis) + v3_get(co[ss->tri[t][2]], axis)) / 3.0f;
            leaf_add_tri(ss, (uint32_t)(cen < mid ? ci[0] : ci[1]), t);
        }
        for (uint32_t k = 0; k < vc; k++) {
            uint32_t v = verts[k];
            leaf_add_vert(ss, (uint32_t)(v3_get(co[v], axis) < mid ? ci[0] : ci[1]), v);
        }
        free(tris);
        free(verts);
        // the GPU buffers of the old leaf are the renderer's: it releases them when the node isn't a leaf any more
    }
}

uint32_t sculpt_dyntopo_dab(SculptSession* ss, vec3 center, float radius, float detail, int refine, bool simplify_only) {
    if (!ss || !ss->dyntopo || detail <= 0.0f) return 0;
    float max_len = detail, min_len = detail * 0.4f;
    uint32_t done = 0, cap = 0;
    EdgeCand* cand = NULL;
    for (int round = 0; round < 4; round++) {
        uint32_t changed = 0;
        int* nodes = NULL;
        int nn = leaves_in(ss, center, radius, &nodes);
        if ((refine == SREFINE_SUBDIVIDE || refine == SREFINE_BOTH) && !simplify_only) {
            uint32_t n = gather(ss, nodes, nn, center, radius, max_len, true, &cand, &cap);
            qsort(cand, n, sizeof *cand, cmp_long);
            n = unique_cands(cand, n);
            for (uint32_t i = 0; i < n; i++) {
                const vec3* co = ss->m->co;
                uint32_t a = cand[i].a, b = cand[i].b;
                if (a >= ss->m->vert_count || b >= ss->m->vert_count) continue;
                if (v3_len(v3_sub(co[a], co[b])) <= max_len) continue;
                uint32_t before = ss->tri_count;
                split_edge(ss, a, b);
                changed += ss->tri_count != before;
            }
        }
        free(nodes);
        nn = leaves_in(ss, center, radius, &nodes);
        if (refine == SREFINE_COLLAPSE || refine == SREFINE_BOTH || simplify_only) {
            uint32_t n = gather(ss, nodes, nn, center, radius, min_len, false, &cand, &cap);
            qsort(cand, n, sizeof *cand, cmp_short);
            n = unique_cands(cand, n);
            for (uint32_t i = 0; i < n; i++) {
                uint32_t a = cand[i].a, b = cand[i].b;
                uint32_t vc = ss->m->vert_count;
                if (a >= vc || b >= vc) continue;
                const vec3* co = ss->m->co;
                if (v3_len(v3_sub(co[a], co[b])) >= min_len) continue;
                // a vertex killed earlier may have been replaced by the last one: the pair must still be an edge
                uint32_t t1, t2;
                int cnt;
                edge_tris(ss, a, b, &t1, &t2, &cnt);
                if (cnt != 2) continue;
                if (collapse_edge(ss, a, b)) {
                    changed++;
                    // the candidates naming the moved last vertex now point at b's slot: refresh the rest
                    uint32_t moved_from = ss->m->vert_count; // the old last index
                    for (uint32_t q = i + 1; q < n; q++) {
                        if (cand[q].a == b || cand[q].b == b) cand[q].a = cand[q].b = 0; // gone
                        if (cand[q].a == moved_from) cand[q].a = b;
                        if (cand[q].b == moved_from) cand[q].b = b;
                    }
                }
            }
        }
        free(nodes);
        done += changed;
        if (!changed) break;
    }
    free(cand);
    if (done) split_big_leaves(ss);
    return done;
}

uint32_t sculpt_dyntopo_flood(SculptSession* ss, float detail, int refine) {
    if (!ss || !ss->dyntopo) return 0;
    Mesh* m = ss->m;
    vec3 c = v3_scale(v3_add(m->bmin, m->bmax), 0.5f);
    float r = v3_len(v3_sub(m->bmax, m->bmin)) + 1.0f;
    uint32_t total = 0;
    for (int it = 0; it < 32; it++) {
        // bounds for the whole mesh first (the mesh's may be stale)
        sculpt_update_bounds_all(ss);
        c = v3_scale(v3_add(ss->nodes[ss->root].bmin, ss->nodes[ss->root].bmax), 0.5f);
        r = v3_len(v3_sub(ss->nodes[ss->root].bmax, ss->nodes[ss->root].bmin)) + 1.0f;
        uint32_t n = sculpt_dyntopo_dab(ss, c, r, detail, refine, false);
        total += n;
        sculpt_update(ss);
        if (!n) break;
    }
    return total;
}

// --- enabling ---

bool sculpt_dyntopo_enable(SculptSession* ss, char* err, int err_cap) {
    Mesh* m = ss->m;
    if (m->sk) {
        snprintf(err, (size_t)err_cap, "%s", TR("A topologia dinâmica não funciona com shape keys"));
        return false;
    }
    if (m->sd && m->sd->mr) {
        snprintf(err, (size_t)err_cap, "%s", TR("A topologia dinâmica não funciona com multires"));
        return false;
    }
    // every face a triangle (attributes kept: material, smooth, UVs, face set, hidden)
    bool tris = true;
    for (uint32_t f = 0; f < m->face_count && tris; f++) tris = m->face_size[f] == 3;
    bool packed = true;
    for (uint32_t f = 0; f < m->face_count && packed; f++) packed = m->face_start[f] == 3 * f;
    if (!tris || !packed) {
        uint32_t T = 0;
        for (uint32_t f = 0; f < m->face_count; f++) T += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
        uint32_t* loops = malloc(sizeof *loops * 3 * (T ? T : 1));
        float(*uv)[2] = malloc(sizeof *uv * 3 * (T ? T : 1));
        uint8_t* lflag = calloc(3 * (T ? T : 1), 1);
        uint32_t* fstart = malloc(sizeof *fstart * (T ? T : 1));
        uint32_t* fsize = malloc(sizeof *fsize * (T ? T : 1));
        uint16_t* fmat = malloc(sizeof *fmat * (T ? T : 1));
        uint16_t* fpick = malloc(sizeof *fpick * (T ? T : 1));
        uint8_t* fflag = malloc(T ? T : 1);
        uint32_t* fremap = malloc(sizeof *fremap * (T ? T : 1)); // new face -> old face
        uint32_t* buf = malloc(sizeof *buf * 3 * 1024);
        if (!loops || !uv || !lflag || !fstart || !fsize || !fmat || !fpick || !fflag || !fremap || !buf) {
            free(loops), free(uv), free(lflag), free(fstart), free(fsize), free(fmat), free(fpick), free(fflag),
                free(fremap), free(buf);
            snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
            return false;
        }
        uint32_t t = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t n = m->face_size[f], s = m->face_start[f];
            if (n < 3) continue;
            uint32_t* out = n - 2 <= 1024 ? buf : malloc(sizeof *out * 3 * (n - 2));
            if (!out) continue;
            mesh_face_triangles(m, f, 0, out);
            for (uint32_t i = 0; i < n - 2; i++, t++) {
                for (int k = 0; k < 3; k++) {
                    uint32_t l = s + out[3 * i + k];
                    loops[3 * t + k] = m->loops[l];
                    uv[3 * t + k][0] = m->uv ? m->uv[l][0] : 0.0f;
                    uv[3 * t + k][1] = m->uv ? m->uv[l][1] : 0.0f;
                }
                fstart[t] = 3 * t;
                fsize[t] = 3;
                fmat[t] = m->face_mat ? m->face_mat[f] : 0;
                fpick[t] = m->face_pick ? m->face_pick[f] : 0;
                fflag[t] = m->fflag ? m->fflag[f] : 0;
                fremap[t] = f;
            }
            if (out != buf) free(out);
        }
        free(buf);
        // the face sets and hidden faces by the old face
        if (m->sd) {
            int32_t* fs = sculpt_fsets(m);
            uint8_t* h = sculpt_hide(m);
            int32_t* nfs = fs ? malloc(sizeof *nfs * (T ? T : 1)) : NULL;
            uint8_t* nh = h ? malloc(T ? T : 1) : NULL;
            for (uint32_t i = 0; i < T; i++) {
                if (nfs) nfs[i] = fs[fremap[i]];
                if (nh) nh[i] = h[fremap[i]];
            }
            free(m->sd->fset);
            free(m->sd->hide);
            m->sd->fset = nfs;
            m->sd->fset_n = m->sd->fset_cap = nfs ? T : 0;
            m->sd->hide = nh;
            m->sd->hide_n = m->sd->hide_cap = nh ? T : 0;
        }
        free(fremap);
        free(m->loops), free(m->uv), free(m->lflag), free(m->face_start), free(m->face_size), free(m->face_mat),
            free(m->face_pick), free(m->fflag);
        m->loops = loops, m->uv = uv, m->lflag = lflag, m->face_start = fstart, m->face_size = fsize;
        m->face_mat = fmat, m->face_pick = fpick, m->fflag = fflag;
        m->loop_count = m->loop_cap = 3 * T;
        m->face_count = m->face_cap = T;
        m->shade_revision++;
        m->uv_revision++;
        m->pick_revision++;
        mesh_rebuild(m);
    }
    ss->dyntopo = false;
    if (!sculpt_session_rebuild(ss)) {
        snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
        return false;
    }
    // the corner lists replace the static adjacency
    free(ss->vt_start), free(ss->vt), free(ss->vv_start), free(ss->vv);
    ss->vt_start = ss->vt = ss->vv_start = ss->vv = NULL;
    free(ss->corner_next);
    free(ss->vert_corner);
    ss->corner_next = malloc(sizeof *ss->corner_next * 3 * (size_t)ss->tri_cap);
    ss->vert_corner = malloc(sizeof *ss->vert_corner * (size_t)ss->vert_cap);
    if (!ss->corner_next || !ss->vert_corner) {
        snprintf(err, (size_t)err_cap, "%s", TR("Memória insuficiente"));
        return false;
    }
    // the triangles are the mesh's loops from now on (session_tris made a copy)
    if (!ss->tri_alias) free(ss->tri);
    refresh_tri_alias(ss);
    for (uint32_t t = 0; t < ss->tri_count; t++) ss->tri_face[t] = t;
    ss->dyntopo = true;
    build_corner_lists(ss);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        uint8_t f = (uint8_t)(ss->vflag[v] & ~(SVF_BOUNDARY | SVF_CORNER));
        if (vert_boundary(ss, v)) f |= SVF_BOUNDARY;
        ss->vflag[v] = f;
    }
    ss->topo_dirty = false;
    return true;
}

void sculpt_dyntopo_disable(SculptSession* ss) {
    if (!ss || !ss->dyntopo) return;
    if (ss->topo_dirty) sculpt_dyntopo_write_mesh(ss);
    free(ss->corner_next);
    free(ss->vert_corner);
    ss->corner_next = ss->vert_corner = NULL;
    ss->dyntopo = false;
    ss->tri = NULL; // aliased the mesh's loops
    ss->tri_alias = false;
    sculpt_session_rebuild(ss);
}

void sculpt_dyntopo_write_mesh(SculptSession* ss) {
    Mesh* m = ss->m;
    m->shade_revision++;
    m->uv_revision++;
    mesh_rebuild(m);
    refresh_tri_alias(ss);
    ss->topo_dirty = false;
    ss->vert_count = m->vert_count;
    ss->serial++;
}

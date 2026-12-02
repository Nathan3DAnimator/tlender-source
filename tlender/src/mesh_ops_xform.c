// Edit Mode tools of the toolbar that move the selected vertices (Smooth, Randomize, Push/Pull, To Sphere, Shear) and
// the small topology edits of Rip Edge (Extend Vertices) and Poly Build, as Blender's vertices_smooth,
// transform.vertex_random / push_pull / tosphere / shear, mesh.rip_edge and mesh.polybuild_*_at_cursor. No UI.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops.h"
#include "mesh_ops_util.h"

// ---------------------------------------------------------------------------
// Moving the selected vertices
// ---------------------------------------------------------------------------

void vert_xform_params_default(VertXformParams* p, int kind) {
    memset(p, 0, sizeof *p);
    p->kind = kind;
    p->repeat = 1;
    p->axis[0] = p->axis[1] = p->axis[2] = true;
    if (kind == VXF_SMOOTH) p->value = 0.5f; // Blender's vertices_smooth factor
}

// The selected vertices' neighbors through edges (face edges and loose edges), CSR.
static bool vert_neighbors(const Mesh* m, uint32_t** start_out, uint32_t** adj_out) {
    uint32_t nv = m->vert_count, ne = m->edge_count, nl = m->loose_count;
    uint32_t* start = calloc(nv + 2, sizeof *start);
    uint32_t* adj = malloc(sizeof *adj * (2 * (ne + nl) + 1));
    if (!start || !adj) {
        free(start), free(adj);
        return false;
    }
    for (uint32_t e = 0; e < ne; e++) start[m->edges[e][0] + 2]++, start[m->edges[e][1] + 2]++;
    for (uint32_t e = 0; e < nl; e++) start[m->loose[e][0] + 2]++, start[m->loose[e][1] + 2]++;
    for (uint32_t v = 0; v < nv; v++) start[v + 2] += start[v + 1];
    for (uint32_t e = 0; e < ne + nl; e++) {
        const uint32_t* p = e < ne ? m->edges[e] : m->loose[e - ne];
        adj[start[p[0] + 1]++] = p[1];
        adj[start[p[1] + 1]++] = p[0];
    }
    *start_out = start;
    *adj_out = adj;
    return true;
}

// A small deterministic generator (xorshift64*) for Randomize: the same seed moves the same way.
static uint64_t rnd_next(uint64_t* s) {
    *s ^= *s >> 12;
    *s ^= *s << 25;
    *s ^= *s >> 27;
    return *s * 0x2545F4914F6CDD1DULL;
}
static float rnd_float(uint64_t* s) { return (float)(rnd_next(s) >> 40) / 16777216.0f; }

uint32_t mesh_vert_xform(Mesh* m, const VertXformParams* p) {
    uint32_t nv = m->vert_count, nsel = 0;
    for (uint32_t v = 0; v < nv; v++) nsel += m->vsel[v] ? 1 : 0;
    if (!nsel) return 0;
    switch (p->kind) {
    case VXF_SMOOTH: { // bmo_smooth_vert, `repeat` times: each vertex toward the mean of its edge neighbors
        uint32_t *start, *adj;
        if (!vert_neighbors(m, &start, &adj)) return 0;
        vec3* cos = malloc(sizeof *cos * nv);
        if (!cos) {
            free(start), free(adj);
            return 0;
        }
        int rep = p->repeat < 1 ? 1 : p->repeat;
        for (int r = 0; r < rep; r++) {
            for (uint32_t v = 0; v < nv; v++) {
                if (!m->vsel[v]) continue;
                uint32_t a = start[v], b = start[v + 1];
                if (a == b) {
                    cos[v] = m->co[v];
                    continue;
                }
                vec3 s = v3(0, 0, 0);
                for (uint32_t i = a; i < b; i++) s = v3_add(s, m->co[adj[i]]);
                s = v3_scale(s, 1.0f / (float)(b - a));
                cos[v] = mo_lerp(m->co[v], s, p->value);
            }
            for (uint32_t v = 0; v < nv; v++) {
                if (!m->vsel[v]) continue;
                if (p->axis[0]) m->co[v].x = cos[v].x;
                if (p->axis[1]) m->co[v].y = cos[v].y;
                if (p->axis[2]) m->co[v].z = cos[v].z;
            }
        }
        free(cos), free(start), free(adj);
        break;
    }
    case VXF_RANDOMIZE: { // a random direction (blended toward the vertex normal) and length (`uniform` evens it)
        vec3* vn = NULL;
        if (p->normal > 0.0f) {
            vn = calloc(nv, sizeof *vn);
            for (uint32_t f = 0; vn && f < m->face_count; f++) {
                vec3 n = mesh_face_normal(m, f);
                for (uint32_t i = 0; i < m->face_size[f]; i++) {
                    uint32_t v = m->loops[m->face_start[f] + i];
                    vn[v] = v3_add(vn[v], n);
                }
            }
        }
        uint64_t s = 0x9E3779B97F4A7C15ULL ^ ((uint64_t)p->seed * 0xD1B54A32D192ED03ULL);
        if (!s) s = 1;
        for (uint32_t v = 0; v < nv; v++) {
            if (!m->vsel[v]) continue;
            vec3 d;
            do { // a direction inside the unit ball, by rejection
                d = v3(rnd_float(&s) * 2.0f - 1.0f, rnd_float(&s) * 2.0f - 1.0f, rnd_float(&s) * 2.0f - 1.0f);
            } while (mo_len_sq(d) > 1.0f || mo_len_sq(d) < 1e-8f);
            mo_normalize(&d);
            float len = p->value * ((1.0f - p->uniform) * rnd_float(&s) + p->uniform);
            if (vn && p->normal > 0.0f) {
                vec3 n = vn[v];
                if (mo_normalize(&n) > 0.0f) {
                    if (v3_dot(d, n) < 0.0f) n = v3_scale(n, -1.0f);
                    d = mo_lerp(d, n, p->normal);
                    mo_normalize(&d);
                }
            }
            m->co[v] = mo_madd(m->co[v], d, len);
        }
        free(vn);
        break;
    }
    case VXF_PUSH_PULL: // toward the center by the distance (Blender: positive pulls in)
        for (uint32_t v = 0; v < nv; v++) {
            if (!m->vsel[v]) continue;
            vec3 d = v3_sub(p->center, m->co[v]);
            if (mo_normalize(&d) <= 0.0f) continue;
            m->co[v] = mo_madd(m->co[v], d, p->value);
        }
        break;
    case VXF_TO_SPHERE: { // each vertex's distance to the center blended toward their mean
        double r = 0.0;
        for (uint32_t v = 0; v < nv; v++)
            if (m->vsel[v]) r += mo_dist(m->co[v], p->center);
        float radius = (float)(r / nsel);
        for (uint32_t v = 0; v < nv; v++) {
            if (!m->vsel[v]) continue;
            vec3 d = v3_sub(m->co[v], p->center);
            float len = mo_normalize(&d);
            m->co[v] = mo_madd(p->center, d, len * (1.0f - p->value) + radius * p->value);
        }
        break;
    }
    case VXF_SHEAR: // along shear_x by value times the distance along shear_y (Blender's shear matrix)
        for (uint32_t v = 0; v < nv; v++) {
            if (!m->vsel[v]) continue;
            float y = v3_dot(v3_sub(m->co[v], p->center), p->shear_y);
            m->co[v] = mo_madd(m->co[v], p->shear_x, p->value * y);
        }
        break;
    default: return 0;
    }
    mesh_update_positions(m);
    return nsel;
}

// ---------------------------------------------------------------------------
// New vertices inside edges (Rip Edge, Poly Build's split)
// ---------------------------------------------------------------------------

typedef struct EdgeIns {
    uint32_t a, b; // a < b
    uint32_t v;    // the new vertex
    float t;       // its place from a toward b
    uint32_t v2;   // a second new vertex after v (toward b), UINT32_MAX: none
} EdgeIns;

static int ins_cmp(const void* x, const void* y) {
    const EdgeIns *p = x, *q = y;
    if (p->a != q->a) return p->a < q->a ? -1 : 1;
    return p->b < q->b ? -1 : (p->b > q->b ? 1 : 0);
}

static const EdgeIns* ins_find(const EdgeIns* ins, uint32_t n, uint32_t a, uint32_t b) {
    EdgeIns key = { a < b ? a : b, a < b ? b : a, 0, 0.0f, 0 };
    return bsearch(&key, ins, n, sizeof *ins, ins_cmp);
}

// Puts vertex ins[i].v between the ends of each edge, in every face using it (UVs interpolated) and in loose edges.
static void insert_in_edges(Mesh* m, EdgeIns* ins, uint32_t n) {
    if (!n) return;
    qsort(ins, n, sizeof *ins, ins_cmp);
    uint32_t extra = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            const EdgeIns* e = ins_find(ins, n, m->loops[s + i], m->loops[s + (i + 1) % k]);
            if (e) extra += e->v2 == UINT32_MAX ? 1 : 2;
        }
    }
    if (extra) {
        uint32_t nl = m->loop_count + extra;
        uint32_t* loops = malloc(sizeof *loops * nl);
        float(*uv)[2] = malloc(sizeof *uv * nl);
        uint8_t* lflag = malloc(nl);
        if (!loops || !uv || !lflag) {
            free(loops), free(uv), free(lflag);
            return;
        }
        uint32_t o = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], k = m->face_size[f], o0 = o;
            for (uint32_t i = 0; i < k; i++) {
                uint32_t a = m->loops[s + i], j = s + (i + 1) % k, b = m->loops[j];
                loops[o] = a;
                uv[o][0] = m->uv[s + i][0], uv[o][1] = m->uv[s + i][1];
                lflag[o++] = m->lflag[s + i];
                const EdgeIns* e = ins_find(ins, n, a, b);
                if (!e) continue;
                // walking a -> b: the new vertices in that order (v is the one nearer e->a)
                bool along = e->a == a;
                uint32_t first = e->v, second = e->v2;
                if (!along && second != UINT32_MAX) first = e->v2, second = e->v;
                float t = along ? e->t : 1.0f - e->t;
                for (int q = 0; q < 2; q++) {
                    uint32_t nvx = q == 0 ? first : second;
                    if (nvx == UINT32_MAX) break;
                    float tq = e->v2 == UINT32_MAX ? t : (q == 0 ? 0.0f : 1.0f);
                    loops[o] = nvx;
                    uv[o][0] = m->uv[s + i][0] + (m->uv[j][0] - m->uv[s + i][0]) * tq;
                    uv[o][1] = m->uv[s + i][1] + (m->uv[j][1] - m->uv[s + i][1]) * tq;
                    lflag[o++] = 0;
                }
            }
            m->face_start[f] = o0;
            m->face_size[f] = o - o0;
        }
        free(m->loops), free(m->uv), free(m->lflag);
        m->loops = loops;
        m->uv = uv;
        m->lflag = lflag;
        m->loop_count = m->loop_cap = nl;
    }
    uint32_t nloose = m->loose_count;
    for (uint32_t e = 0; e < nloose; e++) {
        const EdgeIns* x = ins_find(ins, n, m->loose[e][0], m->loose[e][1]);
        if (!x) continue;
        uint32_t a = x->a, b = x->b, mid = x->v, last = x->v2 == UINT32_MAX ? x->v : x->v2;
        m->loose[e][0] = a < mid ? a : mid;
        m->loose[e][1] = a < mid ? mid : a;
        if (x->v2 != UINT32_MAX) mesh_add_loose_edge(m, x->v, x->v2);
        mesh_add_loose_edge(m, last, b);
    }
}

static uint32_t new_vert_on_edge(Mesh* m, uint32_t a, uint32_t b, float t, vec3 co) {
    uint32_t src[2] = { a, b };
    float w[2] = { 1.0f - t, t };
    uint32_t v = mesh_vert_interp(m, src, w, 2);
    m->co[v] = co;
    return v;
}

// The vertices joined to v by an edge (faces and loose), into out (at most cap). Returns how many.
static uint32_t edges_of_vert(const Mesh* m, uint32_t v, uint32_t* out, uint32_t cap) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count + m->loose_count && n < cap; e++) {
        const uint32_t* p = e < m->edge_count ? m->edges[e] : m->loose[e - m->edge_count];
        if (p[0] == v) out[n++] = p[1];
        else if (p[1] == v) out[n++] = p[0];
    }
    return n;
}

uint32_t mesh_rip_edge(Mesh* m, vec3 ray_o, vec3 ray_d) {
    uint32_t nv = m->vert_count;
    EdgeIns* ins = malloc(sizeof *ins * (nv + 1));
    uint32_t* split = malloc(sizeof *split * (nv + 1)); // the vertices extended
    uint32_t *start = NULL, *adj = NULL;
    if (!ins || !split || !vert_neighbors(m, &start, &adj)) {
        free(ins), free(split);
        return 0;
    }
    uint32_t n = 0, ns = 0;
    mo_normalize(&ray_d);
    for (uint32_t v = 0; v < nv; v++) {
        if (!m->vsel[v]) continue;
        const uint32_t* nb = adj + start[v];
        uint32_t k = start[v + 1] - start[v];
        // one selected edge: extend along it; none: the edge pointing nearest the mouse ray; several: left alone
        uint32_t best = UINT32_MAX, sel = 0;
        for (uint32_t i = 0; i < k; i++)
            if (m->vsel[nb[i]]) sel++, best = nb[i];
        if (sel > 1) continue;
        if (sel == 0) {
            float best_ang = 1e30f;
            vec3 rel = v3_sub(m->co[v], ray_o);
            vec3 to_ray = v3_sub(mo_madd(ray_o, ray_d, v3_dot(rel, ray_d)), m->co[v]);
            mo_normalize(&to_ray);
            for (uint32_t i = 0; i < k; i++) {
                vec3 dir = v3_sub(m->co[nb[i]], m->co[v]);
                mo_normalize(&dir);
                float ang = mo_angle_normalized(to_ray, dir);
                if (ang < best_ang) best_ang = ang, best = nb[i];
            }
        }
        if (best == UINT32_MAX) continue;
        uint32_t nwv = new_vert_on_edge(m, v, best, 0.0f, m->co[v]);
        split[ns++] = v;
        // both ends of one selected edge: two new vertices on it (Blender extends the second along the first's edge)
        uint32_t a = v < best ? v : best, b = v < best ? best : v, j = 0;
        while (j < n && !(ins[j].a == a && ins[j].b == b)) j++;
        if (j < n) {
            if (v == a) ins[j].v2 = ins[j].v, ins[j].v = nwv;
            else ins[j].v2 = nwv;
            continue;
        }
        ins[n++] = (EdgeIns){ a, b, nwv, v == a ? 0.0f : 1.0f, UINT32_MAX };
    }
    if (n) {
        insert_in_edges(m, ins, n);
        for (uint32_t i = 0; i < ns; i++) m->vsel[split[i]] = false;
        for (uint32_t i = 0; i < n; i++) {
            m->vsel[ins[i].v] = true;
            if (ins[i].v2 != UINT32_MAX) m->vsel[ins[i].v2] = true;
        }
        mesh_rebuild(m);
    }
    free(ins), free(split), free(start), free(adj);
    return ns;
}

uint32_t mesh_split_edge_at(Mesh* m, uint32_t a, uint32_t b, vec3 co) {
    if (a == b || a >= m->vert_count || b >= m->vert_count) return UINT32_MAX;
    vec3 ab = v3_sub(m->co[b], m->co[a]);
    float l2 = mo_len_sq(ab);
    float t = l2 > 0.0f ? v3_dot(v3_sub(co, m->co[a]), ab) / l2 : 0.5f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    uint32_t v = new_vert_on_edge(m, a, b, t, co);
    EdgeIns e = { a < b ? a : b, a < b ? b : a, v, a < b ? t : 1.0f - t, UINT32_MAX };
    insert_in_edges(m, &e, 1);
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
    m->vsel[v] = true;
    mesh_rebuild(m);
    return v;
}

// ---------------------------------------------------------------------------
// Poly Build
// ---------------------------------------------------------------------------

// The face using edge a-b with a then b in its corners (or b then a when reversed is set): its index and the corner
// at a, UINT32_MAX when none.
static uint32_t face_with_edge(const Mesh* m, uint32_t a, uint32_t b, bool* forward) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            uint32_t p = m->loops[s + i], q = m->loops[s + (i + 1) % k];
            if ((p == a && q == b) || (p == b && q == a)) {
                *forward = p == a;
                return f;
            }
        }
    }
    return UINT32_MAX;
}

static uint32_t face_count_on_edge(const Mesh* m, uint32_t a, uint32_t b) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            uint32_t p = m->loops[s + i], q = m->loops[s + (i + 1) % k];
            if ((p == a && q == b) || (p == b && q == a)) n++;
        }
    }
    return n;
}

static bool is_loose_edge(const Mesh* m, uint32_t a, uint32_t b) {
    for (uint32_t e = 0; e < m->loose_count; e++)
        if ((m->loose[e][0] == a && m->loose[e][1] == b) || (m->loose[e][0] == b && m->loose[e][1] == a)) return true;
    return false;
}

static void select_only(Mesh* m, uint32_t v) {
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
    if (v < m->vert_count) m->vsel[v] = true;
}

static void copy_face_attrs(Mesh* m, uint32_t dst, uint32_t src) {
    if (src == UINT32_MAX) return;
    m->face_mat[dst] = m->face_mat[src];
    m->fflag[dst] = m->fflag[src];
}

uint32_t mesh_polybuild_face_at(Mesh* m, int kind, uint32_t idx, vec3 co, bool create_quads) {
    uint32_t v_new = UINT32_MAX;
    if (kind == POLYBUILD_EDGE && idx < m->edge_count + m->loose_count) {
        const uint32_t* e = idx < m->edge_count ? m->edges[idx] : m->loose[idx - m->edge_count];
        uint32_t a = e[0], b = e[1];
        bool fwd = false;
        uint32_t f = face_with_edge(m, a, b, &fwd);
        if (f != UINT32_MAX && m->face_size[f] == 3 && create_quads) return mesh_split_edge_at(m, a, b, co);
        v_new = mesh_add_vert(m, co);
        // the triangle runs against the existing face on the edge (consistent normals)
        uint32_t tri[3] = { fwd ? b : a, fwd ? a : b, v_new };
        mesh_add_face(m, tri, 3);
        copy_face_attrs(m, m->face_count - 1, f);
    } else if (kind == POLYBUILD_VERT && idx < m->vert_count) {
        uint32_t v = idx, nb[64], pair[2], np = 0;
        uint32_t k = edges_of_vert(m, v, nb, 64);
        // two boundary edges (else two wire edges) make a quad with the new vertex; anything else: a new edge
        for (int wire = 0; wire < 2 && np < 2; wire++) {
            np = 0;
            for (uint32_t i = 0; i < k; i++) {
                bool ok = wire ? is_loose_edge(m, v, nb[i]) : face_count_on_edge(m, v, nb[i]) == 1;
                if (!ok) continue;
                if (np == 2) {
                    np = 0;
                    break;
                }
                pair[np++] = nb[i];
            }
            if (np == 1) np = 0;
        }
        v_new = mesh_add_vert(m, co);
        if (np == 2) {
            vec3 d0 = v3_sub(m->co[pair[0]], m->co[v]), d1 = v3_sub(m->co[pair[1]], m->co[v]);
            if (mo_len_sq(d0) < mo_len_sq(d1)) {
                uint32_t t = pair[0];
                pair[0] = pair[1], pair[1] = t;
            }
            bool fwd = false;
            uint32_t f = face_with_edge(m, v, pair[0], &fwd);
            uint32_t quad[4] = { v, pair[0], v_new, pair[1] };
            if (f != UINT32_MAX && fwd) quad[1] = pair[1], quad[3] = pair[0];
            mesh_add_face(m, quad, 4);
            copy_face_attrs(m, m->face_count - 1, f);
            // the wire edges are now edges of the quad
            uint32_t w = 0;
            for (uint32_t e = 0; e < m->loose_count; e++) {
                bool used = (m->loose[e][0] == v || m->loose[e][1] == v) &&
                            (m->loose[e][0] == pair[0] || m->loose[e][1] == pair[0] || m->loose[e][0] == pair[1] ||
                             m->loose[e][1] == pair[1]);
                if (used) continue;
                m->loose[w][0] = m->loose[e][0];
                m->loose[w++][1] = m->loose[e][1];
            }
            m->loose_count = w;
        } else {
            mesh_add_loose_edge(m, v, v_new);
        }
    } else {
        v_new = mesh_add_vert(m, co); // a lone vertex (kept while selected, see mesh_compact_verts)
    }
    select_only(m, v_new);
    mesh_rebuild(m);
    return v_new;
}

uint32_t mesh_polybuild_delete_at(Mesh* m, int kind, uint32_t idx) {
    if (kind == POLYBUILD_FACE && idx < m->face_count) { // the face goes (its vertices stay with the other faces)
        for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
        for (uint32_t i = 0; i < m->face_size[idx]; i++) m->vsel[m->loops[m->face_start[idx] + i]] = true;
        uint32_t r = mesh_delete(m, SELECT_FACE);
        for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
        return r;
    }
    if (kind != POLYBUILD_VERT || idx >= m->vert_count) return 0;
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = i == idx;
    uint32_t r = mesh_dissolve_verts(m, false);
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
    mesh_rebuild(m);
    return r;
}

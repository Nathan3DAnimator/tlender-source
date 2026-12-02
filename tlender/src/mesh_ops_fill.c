// Building and removing faces (mesh_ops.h): Bridge Edge Loops, Fill, Grid Fill, Dissolve (vertices, edges, faces,
// limited), Rip, Split, Separate, Duplicate, Spin, Poke, Triangulate, Tris to Quads, Subdivide, normals and the edge
// data (crease, bevel weight).
#include "mesh_ops.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_topo.h"

void bridge_params_default(BridgeParams* p) {
    memset(p, 0, sizeof *p);
    p->merge_factor = 0.5f;
    p->smoothness = 1.0f;
}

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

// Copies every vertex and every face not in skip (per face 1), returns the builder ready for more faces.
static bool build_except(TopoBuild* b, Mesh* m, const uint8_t* skip) {
    if (!tb_begin(b, m)) return false;
    for (uint32_t v = 0; v < m->vert_count; v++) tb_vert_copy_once(b, v);
    for (uint32_t f = 0; f < m->face_count; f++)
        if (!skip || !skip[f]) tb_face_copy(b, f);
    return true;
}

// Removes the vertices no face nor loose edge uses (after an operator left some behind).
static void drop_unused_verts(Mesh* m) {
    uint8_t* used = calloc(m->vert_count + 1, 1);
    if (!used) return;
    for (uint32_t l = 0; l < m->loop_count; l++) used[m->loops[l]] = 1;
    for (uint32_t e = 0; e < m->loose_count; e++) used[m->loose[e][0]] = used[m->loose[e][1]] = 1;
    uint32_t unused = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) unused += !used[v];
    if (unused) {
        TopoBuild b;
        if (tb_begin(&b, m)) {
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (used[v]) b.out.vsel[tb_vert_copy_once(&b, v)] = m->vsel[v];
            for (uint32_t f = 0; f < m->face_count; f++) tb_face_copy(&b, f);
            tb_finish(&b, m);
        }
    }
    free(used);
}

// The boundary of a set of faces (group[f] == g) as loops of directed half-edges, each loop as a vertex list in the
// faces' winding. Returns the loop count; loops[0..] point into *buf with starts in *starts (count + 1 entries).
static uint32_t region_boundary(const Mesh* m, const MeshTopo* t, const uint32_t* group, uint32_t g, uint32_t** buf,
                                uint32_t** starts) {
    // half-edges l (from l's vertex to the next) of the region whose edge has no other loop in the region
    uint32_t cnt = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (group[f] != g) continue;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
            uint32_t e = t->le[l], inside = 0;
            for (uint32_t k = 0; k < mt_ecount(t, e); k++) inside += group[t->lf[mt_eloop(t, e, k)]] == g;
            if (inside == 1) cnt++;
        }
    }
    *buf = malloc(sizeof **buf * (cnt + 1));
    *starts = malloc(sizeof **starts * (cnt + 2));
    uint32_t* hl = malloc(sizeof *hl * (cnt + 1));
    uint8_t* used = calloc(cnt + 1, 1);
    if (!*buf || !*starts || !hl || !used) {
        free(hl);
        free(used);
        return 0;
    }
    uint32_t h = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (group[f] != g) continue;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
            uint32_t e = t->le[l], inside = 0;
            for (uint32_t k = 0; k < mt_ecount(t, e); k++) inside += group[t->lf[mt_eloop(t, e, k)]] == g;
            if (inside == 1) hl[h++] = l;
        }
    }
    uint32_t nloops = 0, nb = 0;
    for (uint32_t i = 0; i < cnt; i++) {
        if (used[i]) continue;
        (*starts)[nloops++] = nb;
        uint32_t cur = i;
        for (uint32_t guard = 0; guard <= cnt; guard++) {
            used[cur] = 1;
            uint32_t l = hl[cur];
            (*buf)[nb++] = mt_lv(t, l);
            uint32_t nextv = mt_lv(t, mt_lnext(t, l)), nx = MT_NONE;
            for (uint32_t j = 0; j < cnt && nx == MT_NONE; j++)
                if (!used[j] && mt_lv(t, hl[j]) == nextv) nx = j;
            if (nx == MT_NONE) break;
            cur = nx;
        }
    }
    (*starts)[nloops] = nb;
    free(hl);
    free(used);
    return nloops;
}

// Faces grouped by union of the edges marked in join (per edge 1): group[f] = the root face. Returns how many faces
// joined others.
static uint32_t group_faces(const Mesh* m, const MeshTopo* t, const uint8_t* join, uint32_t* group) {
    for (uint32_t f = 0; f < m->face_count; f++) group[f] = f;
    uint32_t joined = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!join[e] || mt_ecount(t, e) != 2) continue;
        uint32_t a = uf_find(group, t->lf[mt_eloop(t, e, 0)]), b = uf_find(group, t->lf[mt_eloop(t, e, 1)]);
        if (a != b) {
            group[a < b ? b : a] = a < b ? a : b;
            joined++;
        }
    }
    for (uint32_t f = 0; f < m->face_count; f++) group[f] = uf_find(group, f);
    return joined;
}

// Merges each group of faces with more than one face into one face over its boundary (groups with holes stay).
// drop: vertices to leave out of the merged faces when they become plain corners (dissolve). Returns faces merged.
static uint32_t merge_groups(Mesh* m, const MeshTopo* t, uint32_t* group, const uint8_t* drop) {
    uint32_t* gsize = calloc(m->face_count + 1, sizeof *gsize);
    if (!gsize) return 0;
    for (uint32_t f = 0; f < m->face_count; f++) gsize[group[f]]++;
    TopoBuild b;
    if (!tb_begin(&b, m)) {
        free(gsize);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[tb_vert_copy_once(&b, v)] = false;
    uint32_t merged = 0;
    uint8_t* done = calloc(m->face_count + 1, 1);
    for (uint32_t f = 0; f < m->face_count && done; f++) {
        uint32_t g = group[f];
        if (gsize[g] <= 1) {
            tb_face_copy(&b, f);
            continue;
        }
        if (done[g]) continue;
        done[g] = 1;
        uint32_t *buf = NULL, *starts = NULL;
        uint32_t nl = region_boundary(m, t, group, g, &buf, &starts);
        if (nl != 1 || starts[1] < 3) { // holes or nothing: keep the faces as they were
            for (uint32_t q = 0; q < m->face_count; q++)
                if (group[q] == g) tb_face_copy(&b, q);
            free(buf);
            free(starts);
            continue;
        }
        uint32_t n = starts[1];
        uint32_t* vv = malloc(sizeof *vv * n);
        vec3* pos = malloc(sizeof *pos * n);
        uint32_t k = 0;
        for (uint32_t i = 0; i < n && vv; i++) {
            uint32_t v = buf[i];
            if (drop && drop[v]) continue;
            vv[k] = b.copy_of[v];
            pos[k++] = m->co[v];
        }
        if (vv && k >= 3) {
            // UVs from the group's faces: each corner from a face of the group that has the vertex
            float (*uv)[2] = malloc(sizeof *uv * k);
            for (uint32_t i = 0; i < k && uv; i++) {
                uint32_t sv = b.src_of[vv[i]];
                uv[i][0] = uv[i][1] = 0.0f;
                for (uint32_t q = t->vstart[sv]; q < t->vstart[sv + 1]; q++) {
                    uint32_t l = t->vloops[q];
                    if (group[t->lf[l]] == g && m->uv) {
                        uv[i][0] = m->uv[l][0];
                        uv[i][1] = m->uv[l][1];
                        break;
                    }
                }
            }
            tb_face(&b, f, vv, (const float(*)[2])uv, k);
            free(uv);
            for (uint32_t i = 0; i < k; i++) b.out.vsel[vv[i]] = true;
            merged += gsize[g];
        } else {
            for (uint32_t q = 0; q < m->face_count; q++)
                if (group[q] == g) tb_face_copy(&b, q);
        }
        free(vv);
        free(pos);
        free(buf);
        free(starts);
    }
    free(done);
    free(gsize);
    tb_finish(&b, m);
    return merged;
}

// ---------------------------------------------------------------------------
// Dissolve
// ---------------------------------------------------------------------------

uint32_t mesh_dissolve_faces(Mesh* m, bool use_verts) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint8_t* join = calloc(m->edge_count + 1, 1);
    uint32_t* group = malloc(sizeof *group * (m->face_count + 1));
    uint32_t r = 0;
    if (fsel && join && group) {
        for (uint32_t e = 0; e < m->edge_count; e++)
            join[e] = mt_ecount(&t, e) == 2 && fsel[t.lf[mt_eloop(&t, e, 0)]] && fsel[t.lf[mt_eloop(&t, e, 1)]];
        if (group_faces(m, &t, join, group)) {
            uint8_t* drop = NULL;
            if (use_verts) { // the corners left with two edges inside the merged face go too
                drop = calloc(m->vert_count + 1, 1);
                for (uint32_t v = 0; drop && v < m->vert_count; v++) drop[v] = m->vsel[v] && mt_vdegree(&t, v) == 2;
            }
            r = merge_groups(m, &t, group, drop);
            free(drop);
        }
    }
    free(fsel);
    free(join);
    free(group);
    mesh_topo_free(&t);
    if (r) drop_unused_verts(m);
    return r;
}

uint32_t mesh_dissolve_edges(Mesh* m, bool use_verts) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    uint32_t* group = malloc(sizeof *group * (m->face_count + 1));
    uint32_t r = 0;
    if (esel && group && group_faces(m, &t, esel, group)) {
        uint8_t* drop = NULL;
        if (use_verts) { // vertices of dissolved edges left as plain corners (two edges)
            drop = calloc(m->vert_count + 1, 1);
            for (uint32_t v = 0; drop && v < m->vert_count; v++) {
                if (!m->vsel[v]) continue;
                uint32_t keep = 0;
                for (uint32_t i = t.vestart[v]; i < t.vestart[v + 1]; i++) keep += !esel[t.vedges[i]];
                drop[v] = keep == 2;
            }
        }
        r = merge_groups(m, &t, group, drop);
        free(drop);
    }
    free(esel);
    free(group);
    mesh_topo_free(&t);
    if (r) drop_unused_verts(m);
    return r;
}

uint32_t mesh_dissolve_verts(Mesh* m, bool face_split) {
    (void)face_split;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    // the faces around each selected vertex of more than two edges merge (the vertex leaves the merged face); a
    // vertex of two edges just leaves its faces
    uint32_t V = m->vert_count;
    uint8_t* join = calloc(m->edge_count + 1, 1);
    uint8_t* drop = calloc(V + 1, 1);
    uint32_t* group = malloc(sizeof *group * (m->face_count + 1));
    uint32_t r = 0, any = 0, joins = 0;
    if (join && drop && group) {
        for (uint32_t v = 0; v < V; v++) {
            if (!m->vsel[v]) continue;
            drop[v] = 1;
            any++;
            if (mt_vdegree(&t, v) > 2)
                for (uint32_t i = t.vestart[v]; i < t.vestart[v + 1]; i++) join[t.vedges[i]] = joins = 1;
        }
        if (joins && group_faces(m, &t, join, group)) r = merge_groups(m, &t, group, drop); // keeps vertex order
    }
    free(join);
    free(group);
    mesh_topo_free(&t);
    if (any && drop && m->vert_count == V) {
        TopoBuild b;
        if (tb_begin(&b, m)) {
            for (uint32_t v = 0; v < V; v++) b.out.vsel[tb_vert_copy_once(&b, v)] = m->vsel[v] && !drop[v];
            for (uint32_t f = 0; f < m->face_count; f++) {
                uint32_t s = m->face_start[f], n = m->face_size[f], k = 0;
                bool has = false;
                for (uint32_t i = 0; i < n; i++) has = has || drop[m->loops[s + i]];
                if (!has) {
                    tb_face_copy(&b, f);
                    continue;
                }
                uint32_t* vv = malloc(sizeof *vv * n);
                float (*uv)[2] = malloc(sizeof *uv * n);
                if (!vv || !uv) {
                    free(vv);
                    free(uv);
                    continue;
                }
                for (uint32_t i = 0; i < n; i++) {
                    if (drop[m->loops[s + i]]) continue;
                    vv[k] = b.copy_of[m->loops[s + i]];
                    uv[k][0] = m->uv ? m->uv[s + i][0] : 0.0f;
                    uv[k][1] = m->uv ? m->uv[s + i][1] : 0.0f;
                    k++;
                }
                if (k >= 3) {
                    tb_face(&b, f, vv, (const float(*)[2])uv, k);
                    r++;
                }
                free(vv);
                free(uv);
            }
            tb_finish(&b, m);
        }
    }
    free(drop);
    if (any) drop_unused_verts(m);
    return r ? r : any;
}

uint32_t mesh_dissolve_limited(Mesh* m, float angle_limit, bool use_boundaries) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint32_t* group = malloc(sizeof *group * (m->face_count + 1));
    vec3* fno = malloc(sizeof *fno * (m->face_count + 1));
    uint32_t r = 0;
    if (fsel && group && fno) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            fno[f] = mesh_face_normal(m, f);
            group[f] = f;
        }
        // edges by the angle between their faces, smallest first; a merge keeps the group's normal of its first face
        uint32_t ne = 0;
        uint32_t* order = malloc(sizeof *order * (m->edge_count + 1));
        float* ang = malloc(sizeof *ang * (m->edge_count + 1));
        for (uint32_t e = 0; order && ang && e < m->edge_count; e++) {
            if (mt_ecount(&t, e) != 2) continue;
            uint32_t a = t.lf[mt_eloop(&t, e, 0)], b = t.lf[mt_eloop(&t, e, 1)];
            if (!fsel[a] || !fsel[b]) continue;
            if (!m->vsel[m->edges[e][0]] || !m->vsel[m->edges[e][1]]) continue;
            ang[e] = mo_angle(fno[a], fno[b]);
            if (ang[e] <= angle_limit) order[ne++] = e;
        }
        for (uint32_t i = 1; order && ang && i < ne; i++)
            for (uint32_t j = i; j > 0 && ang[order[j]] < ang[order[j - 1]]; j--) {
                uint32_t tmp = order[j];
                order[j] = order[j - 1];
                order[j - 1] = tmp;
            }
        uint32_t joined = 0;
        for (uint32_t i = 0; order && i < ne; i++) {
            uint32_t e = order[i];
            uint32_t a = uf_find(group, t.lf[mt_eloop(&t, e, 0)]), b = uf_find(group, t.lf[mt_eloop(&t, e, 1)]);
            if (a == b) continue;
            if (mo_angle(fno[a], fno[b]) > angle_limit) continue;
            group[a < b ? b : a] = a < b ? a : b;
            joined++;
        }
        for (uint32_t f = 0; f < m->face_count; f++) group[f] = uf_find(group, f);
        free(order);
        free(ang);
        // straight corners (two edges almost in line) of the merged faces leave them
        uint8_t* drop = calloc(m->vert_count + 1, 1);
        for (uint32_t v = 0; drop && v < m->vert_count; v++) {
            if (!m->vsel[v]) continue;
            // the edges at v that will remain (between different groups or on the boundary)
            uint32_t keep[8], nk = 0;
            bool boundary = false;
            for (uint32_t i = t.vestart[v]; i < t.vestart[v + 1]; i++) {
                uint32_t e = t.vedges[i];
                bool stays = mt_ecount(&t, e) != 2 ||
                             group[t.lf[mt_eloop(&t, e, 0)]] != group[t.lf[mt_eloop(&t, e, 1)]];
                boundary = boundary || mt_ecount(&t, e) < 2;
                if (stays && nk < 8) keep[nk++] = e;
                else if (stays) nk++;
            }
            if (nk != 2 || (boundary && !use_boundaries)) continue;
            vec3 d1 = v3_sub(m->co[mt_eother(&t, keep[0], v)], m->co[v]);
            vec3 d2 = v3_sub(m->co[v], m->co[mt_eother(&t, keep[1], v)]);
            if (mo_angle(d1, d2) <= angle_limit) drop[v] = 1;
        }
        if (joined) r = merge_groups(m, &t, group, drop);
        free(drop);
    }
    free(fsel);
    free(group);
    free(fno);
    mesh_topo_free(&t);
    if (r) drop_unused_verts(m);
    return r;
}

// ---------------------------------------------------------------------------
// Fill, grid fill, bridge
// ---------------------------------------------------------------------------

// The selected edges as chains: returns how many chains; verts of chain c in buf[starts[c]..starts[c+1]), closed[c].
static uint32_t edge_chains(const Mesh* m, const MeshTopo* t, const uint8_t* esel, uint32_t** buf, uint32_t** starts,
                            uint8_t** closed) {
    uint32_t ne = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) ne += esel[e];
    *buf = malloc(sizeof **buf * (ne * 2 + 2));
    *starts = malloc(sizeof **starts * (ne + 2));
    *closed = calloc(ne + 2, 1);
    uint8_t* used = calloc(m->edge_count + 1, 1);
    if (!*buf || !*starts || !*closed || !used) {
        free(used);
        return 0;
    }
    uint32_t nc = 0, nb = 0;
    // start at chain ends (a vertex with one selected edge) first, then the loops
    for (int pass = 0; pass < 2; pass++)
        for (uint32_t e0 = 0; e0 < m->edge_count; e0++) {
            if (!esel[e0] || used[e0]) continue;
            uint32_t start_v = MT_NONE;
            for (int k = 0; k < 2 && start_v == MT_NONE; k++) {
                uint32_t v = m->edges[e0][k], cnt = 0;
                for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1]; i++) cnt += esel[t->vedges[i]];
                if (cnt == 1) start_v = v;
            }
            if (pass == 0 && start_v == MT_NONE) continue;
            if (start_v == MT_NONE) start_v = m->edges[e0][0];
            (*starts)[nc] = nb;
            uint32_t v = start_v, e = e0;
            (*buf)[nb++] = v;
            while (e != MT_NONE) {
                used[e] = 1;
                v = mt_eother(t, e, v);
                uint32_t nx = MT_NONE;
                for (uint32_t i = t->vestart[v]; i < t->vestart[v + 1] && nx == MT_NONE; i++)
                    if (esel[t->vedges[i]] && !used[t->vedges[i]]) nx = t->vedges[i];
                if (v == start_v) {
                    (*closed)[nc] = 1;
                    break;
                }
                (*buf)[nb++] = v;
                e = nx;
            }
            nc++;
        }
    (*starts)[nc] = nb;
    free(used);
    return nc;
}

// Orientation of a new face over the loop: opposite to the faces using its edges (so the winding stays consistent).
static int loop_vote(const Mesh* m, const MeshTopo* t, const uint32_t* v, uint32_t n);
static bool loop_needs_reverse(const Mesh* m, const MeshTopo* t, const uint32_t* v, uint32_t n) {
    return loop_vote(m, t, v, n) > 0;
}

// > 0: the existing faces on the loop's edges run its way (the new face must turn around), < 0: the other way.
static int loop_vote(const Mesh* m, const MeshTopo* t, const uint32_t* v, uint32_t n) {
    (void)m;
    int vote = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a = v[i], b = v[(i + 1) % n];
        uint32_t e = mesh_topo_find_edge(t, a, b);
        if (e == MT_NONE) continue;
        for (uint32_t k = 0; k < mt_ecount(t, e); k++) {
            uint32_t l = mt_eloop(t, e, k);
            vote += mt_lv(t, l) == a ? 1 : -1; // an existing face running a->b: ours must run b->a
        }
    }
    return vote;
}

// The other boundary edge at v (not e): its far vertex, MT_NONE.
static uint32_t boundary_neighbor(const MeshTopo* t, uint32_t v, uint32_t e) {
    for (uint32_t k = t->vestart[v]; k < t->vestart[v + 1]; k++) {
        uint32_t e2 = t->vedges[k];
        if (e2 != e && mt_eboundary(t, e2)) return mt_eother(t, e2, v);
    }
    return MT_NONE;
}

// A face would cover an existing one: some face uses only these vertices (Blender's BM_face_exists_overlap_subset; F
// on faces that are there already makes nothing).
static bool face_overlaps(const Mesh* m, const MeshTopo* t, const uint32_t* v, uint32_t n, uint8_t* mark) {
    bool hit = false;
    for (uint32_t k = 0; k < n; k++) mark[v[k]] = 1;
    for (uint32_t k = 0; k < n && !hit; k++)
        for (uint32_t i = t->vstart[v[k]]; i < t->vstart[v[k] + 1] && !hit; i++) {
            uint32_t f = t->lf[t->vloops[i]], all = 1;
            for (uint32_t j = 0; j < m->face_size[f] && all; j++) all = mark[m->loops[m->face_start[f] + j]];
            hit = all != 0;
        }
    for (uint32_t k = 0; k < n; k++) mark[v[k]] = 0;
    return hit;
}

// The vertices in angle order around their middle, on their best plane (Blender's BM_verts_sort_radial_plane).
static void sort_radial(const Mesh* m, uint32_t* verts, uint32_t nv) {
    vec3 c = v3(0, 0, 0);
    for (uint32_t i = 0; i < nv; i++) c = v3_add(c, m->co[verts[i]]);
    c = v3_scale(c, 1.0f / (float)nv);
    vec3 no = v3(0, 0, 0); // the plane of every pair (any order of the points still gives it), each turned one way
    for (uint32_t i = 0; i < nv; i++)
        for (uint32_t j = i + 1; j < nv; j++) {
            vec3 cr = v3_cross(v3_sub(m->co[verts[i]], c), v3_sub(m->co[verts[j]], c));
            no = v3_add(no, v3_dot(cr, no) < 0.0f ? v3_scale(cr, -1.0f) : cr);
        }
    if (mo_normalize(&no) < 1e-9f) no = v3(0, 0, 1);
    vec3 ax = v3_sub(m->co[verts[0]], c);
    ax = v3_sub(ax, v3_scale(no, v3_dot(ax, no)));
    if (mo_normalize(&ax) < 1e-9f) {
        ax = v3_cross(no, fabsf(no.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0));
        mo_normalize(&ax);
    }
    vec3 ay = v3_cross(no, ax);
    float* angs = malloc(sizeof *angs * nv);
    if (!angs) return;
    for (uint32_t i = 0; i < nv; i++) {
        vec3 d = v3_sub(m->co[verts[i]], c);
        angs[i] = atan2f(v3_dot(d, ay), v3_dot(d, ax));
    }
    for (uint32_t i = 1; i < nv; i++)
        for (uint32_t j = i; j > 0 && angs[j] < angs[j - 1]; j--) {
            float ta = angs[j];
            angs[j] = angs[j - 1];
            angs[j - 1] = ta;
            uint32_t tv = verts[j];
            verts[j] = verts[j - 1];
            verts[j - 1] = tv;
        }
    free(angs);
}

// The polygon v[0..n) holds another vertex of the net inside it (on its plane): not a face of the net but one around
// several (the outside of a ring of faces, say).
static bool cycle_holds_vertex(const Mesh* m, const uint32_t* v, uint32_t n, const uint32_t* net, uint32_t nnet,
                               const uint8_t* on_cycle) {
    vec3 c = v3(0, 0, 0), no = v3(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) c = v3_add(c, m->co[v[i]]);
    c = v3_scale(c, 1.0f / (float)n);
    for (uint32_t i = 0; i < n; i++) no = v3_add(no, v3_cross(v3_sub(m->co[v[i]], c), v3_sub(m->co[v[(i + 1) % n]], c)));
    if (mo_normalize(&no) < 1e-12f) return false;
    vec3 ax = v3_cross(no, fabsf(no.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0));
    mo_normalize(&ax);
    vec3 ay = v3_cross(no, ax);
    float size = 0.0f;
    for (uint32_t i = 0; i < n; i++) size = fmaxf(size, v3_len(v3_sub(m->co[v[i]], c)));
    for (uint32_t k = 0; k < nnet; k++) {
        uint32_t p = net[k];
        if (on_cycle[p]) continue;
        vec3 d = v3_sub(m->co[p], c);
        if (fabsf(v3_dot(d, no)) > 0.25f * size) continue; // off the polygon's plane
        float px = v3_dot(d, ax), py = v3_dot(d, ay);
        bool in = false;
        for (uint32_t i = 0, j = n - 1; i < n; j = i++) {
            vec3 di = v3_sub(m->co[v[i]], c), dj = v3_sub(m->co[v[j]], c);
            float xi = v3_dot(di, ax), yi = v3_dot(di, ay), xj = v3_dot(dj, ax), yj = v3_dot(dj, ay);
            if ((yi > py) != (yj > py) && px < (xj - xi) * (py - yi) / (yj - yi) + xi) in = !in;
        }
        if (in) return true;
    }
    return false;
}

// Blender's edgenet fill (bmo_edgenet_fill, for nets with branches): from each net edge that can take one more face
// (fewer than two, counting the ones made here; those on a face first), the shortest way back through the net makes a
// face, unless it covers faces (existing or made here) or holds a net vertex inside, until no edge makes one. The faces
// go to fv / fs (from *nf, *nfv), turned to agree with the faces around them. Returns how many it made.
static uint32_t edgenet_fill(const Mesh* m, const MeshTopo* t, const uint32_t* sel_e, uint32_t nse, const uint32_t* deg,
                             const uint32_t* vadj, uint32_t* fv, uint32_t* fs, uint32_t* nf, uint32_t* nfv, uint8_t* mark) {
    uint32_t nv = m->vert_count, made = 0, f0 = *nf;
    uint8_t* cap = malloc(nse + 1);   // faces each edge can still take
    uint8_t* tried = calloc(nse + 1, 1);
    uint32_t* prev_e = malloc(sizeof *prev_e * (nv + 1));
    uint32_t* seen = calloc(nv + 1, sizeof *seen);
    uint32_t* queue = malloc(sizeof *queue * (nv + 1));
    uint32_t* cyc = malloc(sizeof *cyc * (nv + 1));
    uint32_t* net = malloc(sizeof *net * (2 * (size_t)nse + 1));
    uint32_t nnet = 0, stamp = 0;
    if (!cap || !tried || !prev_e || !seen || !queue || !cyc || !net) goto done;
    for (uint32_t i = 0; i < nse; i++) {
        uint32_t a, b;
        mesh_edge_verts(m, sel_e[i], &a, &b);
        cap[i] = (uint8_t)(sel_e[i] < m->edge_count ? 2 - mt_ecount(t, sel_e[i]) : 2);
        if (!mark[a]) mark[a] = 1, net[nnet++] = a;
        if (!mark[b]) mark[b] = 1, net[nnet++] = b;
    }
    for (uint32_t k = 0; k < nnet; k++) mark[net[k]] = 0;
    for (bool any = true; any;) {
        any = false;
        for (int pass = 0; pass < 2; pass++)
            for (uint32_t i0 = 0; i0 < nse; i0++) {
                bool on_face = sel_e[i0] < m->edge_count;
                if (!cap[i0] || tried[i0] || on_face != (pass == 0)) continue;
                tried[i0] = 1;
                uint32_t a, b;
                mesh_edge_verts(m, sel_e[i0], &a, &b);
                // breadth first from a to b, without the edge itself
                stamp++;
                uint32_t qh = 0, qt = 0;
                queue[qt++] = a;
                seen[a] = stamp;
                prev_e[a] = MT_NONE;
                while (qh < qt && seen[b] != stamp) {
                    uint32_t v = queue[qh++];
                    for (uint32_t k = deg[v]; k < deg[v + 1]; k++) {
                        uint32_t j = vadj[k], x, y;
                        if (j == i0 || !cap[j]) continue;
                        mesh_edge_verts(m, sel_e[j], &x, &y);
                        uint32_t w = x == v ? y : x;
                        if (seen[w] == stamp) continue;
                        seen[w] = stamp;
                        prev_e[w] = j;
                        queue[qt++] = w;
                    }
                }
                if (seen[b] != stamp) continue;
                uint32_t n = 0;
                for (uint32_t v = b; v != a;) { // b back to a; the edge a-b closes it
                    cyc[n++] = v;
                    uint32_t x, y;
                    mesh_edge_verts(m, sel_e[prev_e[v]], &x, &y);
                    v = x == v ? y : x;
                }
                cyc[n++] = a;
                // over existing faces, or over / under one made here, or around a net vertex: not a face
                bool bad = face_overlaps(m, t, cyc, n, mark);
                for (uint32_t k = 0; k < n; k++) mark[cyc[k]] = 1;
                for (uint32_t f = f0; f < *nf && !bad; f++) {
                    uint32_t all_in = 1, sn = fs[f + 1] - fs[f];
                    for (uint32_t k = 0; k < sn && all_in; k++) all_in = mark[fv[fs[f] + k]];
                    bad = all_in != 0;
                }
                if (!bad) bad = cycle_holds_vertex(m, cyc, n, net, nnet, mark);
                for (uint32_t k = 0; k < n; k++) mark[cyc[k]] = 0;
                for (uint32_t f = f0; f < *nf && !bad; f++) { // a face made here holding all of these
                    uint32_t sn = fs[f + 1] - fs[f], hit = 0;
                    for (uint32_t k = 0; k < sn; k++) mark[fv[fs[f] + k]] = 1;
                    for (uint32_t k = 0; k < n; k++) hit += mark[cyc[k]];
                    for (uint32_t k = 0; k < sn; k++) mark[fv[fs[f] + k]] = 0;
                    bad = hit == n;
                }
                if (bad) continue;
                // the way the faces around it run (existing ones and the ones made here)
                int vote = loop_vote(m, t, cyc, n);
                for (uint32_t f = f0; f < *nf; f++) {
                    uint32_t sn = fs[f + 1] - fs[f];
                    for (uint32_t k = 0; k < sn; k++) {
                        uint32_t p = fv[fs[f] + k], q = fv[fs[f] + (k + 1) % sn];
                        for (uint32_t c = 0; c < n; c++) {
                            if (cyc[c] == p && cyc[(c + 1) % n] == q) vote++;
                            else if (cyc[c] == q && cyc[(c + 1) % n] == p) vote--;
                        }
                    }
                }
                fs[*nf] = *nfv;
                for (uint32_t k = 0; k < n; k++) fv[(*nfv)++] = vote > 0 ? cyc[n - 1 - k] : cyc[k];
                (*nf)++;
                fs[*nf] = *nfv;
                cap[i0]--;
                for (uint32_t v = b; v != a;) {
                    uint32_t j = prev_e[v], x, y;
                    cap[j]--;
                    mesh_edge_verts(m, sel_e[j], &x, &y);
                    v = x == v ? y : x;
                }
                made++;
                any = true;
                memset(tried, 0, nse + 1); // the edges around it may make another now
            }
    }
done:
    free(cap);
    free(tried);
    free(prev_e);
    free(seen);
    free(queue);
    free(cyc);
    free(net);
    return made;
}

// Fill (F), Blender's mesh.edge_face_add (bmo_contextual_create). The selected edges that can take a face are those
// with fewer than two faces: face edges with both vertices selected and the loose edges between selected vertices.
//  - two selected vertices with no edge: an edge;
//  - a net with branches (a vertex with three or more of them): its faces (edgenet_fill);
//  - closed loops of those edges: a face over each;
//  - one open chain: a face closing it (a lone boundary edge: the face with the boundary edges next to it, F2); with
//    one selected vertex off it, a face through that vertex too;
//  - two open chains: one face joining their ends (the pairing that doesn't cross);
//  - else three or more vertices: one face around them in angle order.
// With faces selected only the closed loops are filled (the open chains and the rest are not: the faces merge instead).
// A face over faces that exist (only their vertices) is not made; then two or more selected faces merge into one
// (Blender's dissolve). Loose edges that become face edges stop being loose. Returns the faces made (or merged).
uint32_t mesh_fill(Mesh* m) {
    uint32_t nsel = mesh_selected_vert_count(m);
    if (nsel < 2) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint32_t ne = m->edge_count + m->loose_count;
    uint8_t* esel = mesh_selected_edges_mask(m);
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint32_t* sel_e = malloc(sizeof *sel_e * (ne + 1));        // the selected edges (edit indices: loose after)
    uint32_t* deg = calloc(m->vert_count + 2, sizeof *deg);    // CSR: vertex v's selected edges vadj[deg[v]..deg[v+1])
    uint32_t* vadj = malloc(sizeof *vadj * (2 * (size_t)ne + 1));
    uint8_t* mark = calloc(m->vert_count + 1, 1);
    uint32_t* cv = malloc(sizeof *cv * (2 * (size_t)ne + 2));   // the chains' vertices, back to back
    uint32_t* cs = malloc(sizeof *cs * ((size_t)ne + 2));       // chain c: cv[cs[c] .. cs[c + 1])
    uint8_t* used = calloc(ne + 1, 1);
    uint32_t* fv = malloc(sizeof *fv * (2 * (size_t)ne + m->vert_count + 8)); // the faces to make, back to back
    uint32_t* fs = malloc(sizeof *fs * ((size_t)ne + 3));
    uint32_t r = 0, nfsel = 0, nse = 0;
    if (!esel || !fsel || !sel_e || !deg || !vadj || !mark || !cv || !cs || !used || !fv || !fs) goto out;
    for (uint32_t f = 0; f < m->face_count; f++) nfsel += fsel[f];
    for (uint32_t e = 0; e < ne; e++) {
        uint32_t a, b;
        mesh_edge_verts(m, e, &a, &b);
        bool sel = e < m->edge_count ? esel[e] && mt_ecount(&t, e) < 2 : m->vsel[a] && m->vsel[b] && a != b;
        if (!sel) continue;
        sel_e[nse++] = e;
        deg[a + 2]++;
        deg[b + 2]++;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) deg[v + 2] += deg[v + 1];
    for (uint32_t i = 0; i < nse; i++) {
        uint32_t a, b;
        mesh_edge_verts(m, sel_e[i], &a, &b);
        vadj[deg[a + 1]++] = i;
        vadj[deg[b + 1]++] = i;
    }
#define VDEG(v) (deg[(v) + 1] - deg[v])
    // selected vertices with none of those edges: on no selected face, free (the chain's extra vertex, or the polygon)
    uint32_t nfree = 0, free_v = MT_NONE;
    bool branch = false, on_fsel = false;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (fsel[f])
            for (uint32_t k = 0; k < m->face_size[f]; k++) mark[m->loops[m->face_start[f] + k]] = 1;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (!m->vsel[v]) continue;
        branch = branch || VDEG(v) > 2;
        on_fsel = on_fsel || mark[v];
        if (VDEG(v) == 0 && !mark[v]) nfree++, free_v = v;
        mark[v] = 0;
    }
    memset(mark, 0, m->vert_count + 1);

    // The chains of those edges, each open or closed (chain ends first, then the loops)
    uint32_t nc = 0, nb = 0, nopen = 0, nclosed = 0;
    for (int pass = 0; !branch && pass < 2; pass++)
        for (uint32_t i0 = 0; i0 < nse; i0++) {
            if (used[i0]) continue;
            uint32_t a, b;
            mesh_edge_verts(m, sel_e[i0], &a, &b);
            uint32_t start = VDEG(a) == 1 ? a : VDEG(b) == 1 ? b : MT_NONE;
            if (pass == 0 && start == MT_NONE) continue;
            if (start == MT_NONE) start = a;
            cs[nc] = nb;
            cv[nb++] = start;
            uint32_t v = start, i = i0;
            bool closed = false;
            while (i != MT_NONE) {
                used[i] = 1;
                mesh_edge_verts(m, sel_e[i], &a, &b);
                v = a == v ? b : a;
                if (v == start) {
                    closed = true;
                    break;
                }
                cv[nb++] = v;
                uint32_t nx = MT_NONE;
                for (uint32_t k = deg[v]; k < deg[v + 1] && nx == MT_NONE; k++)
                    if (!used[vadj[k]]) nx = vadj[k];
                i = nx;
            }
            nclosed += closed, nopen += !closed;
            nc++;
        }
    cs[nc] = nb;
#undef VDEG

    uint32_t nfaces = 0, nfv = 0;
    uint32_t next_edge[2] = { MT_NONE, MT_NONE }; // F on one boundary edge: the edge the next F goes on from
    bool netted = false; // edgenet faces: checked and turned already
    if (branch) {
        netted = edgenet_fill(m, &t, sel_e, nse, deg, vadj, fv, fs, &nfaces, &nfv, mark) > 0; // the faces of the net
    } else if (nc == 0 && nsel == 2 && !on_fsel) {
        uint32_t a = MT_NONE, b = MT_NONE;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) {
                if (a == MT_NONE) a = v;
                else b = v;
            }
        bool exists = mesh_topo_find_edge(&t, a, b) != MT_NONE;
        for (uint32_t e = 0; e < m->loose_count && !exists; e++)
            exists = (m->loose[e][0] == a && m->loose[e][1] == b) || (m->loose[e][0] == b && m->loose[e][1] == a);
        if (!exists) {
            mesh_add_loose_edge(m, a, b);
            mesh_rebuild(m);
            r = 1;
        }
    } else if (nopen == 0 && nclosed > 0) { // closed loops: a face each (other lone vertices left alone)
        for (uint32_t c = 0; c < nc; c++) {
            fs[nfaces++] = nfv;
            for (uint32_t k = cs[c]; k < cs[c + 1]; k++) fv[nfv++] = cv[k];
        }
    } else if (nopen == 1 && nclosed == 0 && nfree <= 1 && !on_fsel) {
        uint32_t n = cs[1] - cs[0];
        if (nfree == 1 || n >= 3) {
            fs[nfaces++] = nfv;
            for (uint32_t k = 0; k < n; k++) fv[nfv++] = cv[k];
            if (nfree == 1) fv[nfv++] = free_v; // Blender's "contiguous edges with one free vertex"
        } else {
            // One boundary edge (Blender's F2, on by default there; relatório #98): a face with the boundary edges next
            // to it, a triangle when they meet (the hole closes), else a quad whose far edge is selected for the next F
            uint32_t a = cv[0], b2 = cv[1], e = mesh_topo_find_edge(&t, a, b2);
            uint32_t pa = e != MT_NONE && mt_eboundary(&t, e) ? boundary_neighbor(&t, a, e) : MT_NONE;
            uint32_t pb = pa != MT_NONE ? boundary_neighbor(&t, b2, e) : MT_NONE;
            if (pa != MT_NONE && pb != MT_NONE && pa != b2 && pb != a) {
                fs[nfaces++] = nfv;
                fv[nfv++] = pa, fv[nfv++] = a, fv[nfv++] = b2;
                if (pb != pa) {
                    fv[nfv++] = pb;
                    next_edge[0] = pa, next_edge[1] = pb;
                }
            }
        }
    } else if (nopen == 2 && nclosed == 0 && nfree == 0 && !on_fsel) { // two chains: one face, their ends joined
        const uint32_t *ca = cv + cs[0], *cb = cv + cs[1];
        uint32_t na = cs[1] - cs[0], nb2 = cs[2] - cs[1];
        vec3 a0 = m->co[ca[0]], a1 = m->co[ca[na - 1]], b0 = m->co[cb[0]], b1 = m->co[cb[nb2 - 1]];
        // a's end to b's start and b's end to a's start, or a's end to b's end (b walked backwards)
        float fwd = v3_len(v3_sub(a1, b0)) + v3_len(v3_sub(b1, a0));
        float bwd = v3_len(v3_sub(a1, b1)) + v3_len(v3_sub(b0, a0));
        fs[nfaces++] = nfv;
        for (uint32_t k = 0; k < na; k++) fv[nfv++] = ca[k];
        for (uint32_t k = 0; k < nb2; k++) fv[nfv++] = fwd <= bwd ? cb[k] : cb[nb2 - 1 - k];
    } else if (nclosed == 0 && nsel >= 3 && !on_fsel) { // the rest: one face around the selected vertices
        fs[nfaces++] = nfv;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) fv[nfv++] = v;
        sort_radial(m, fv, nfv);
    }
    fs[nfaces] = nfv;

    // leave out the faces over existing ones (and under three vertices), orient the others
    uint32_t keep = 0, kv = 0;
    for (uint32_t i = 0; i < nfaces; i++) {
        uint32_t* v = fv + fs[i];
        uint32_t n = fs[i + 1] - fs[i];
        if (n < 3 || (!netted && face_overlaps(m, &t, v, n, mark))) continue;
        if (!netted && loop_needs_reverse(m, &t, v, n))
            for (uint32_t k = 0; k < n / 2; k++) {
                uint32_t tmp = v[k];
                v[k] = v[n - 1 - k];
                v[n - 1 - k] = tmp;
            }
        memmove(fv + kv, v, sizeof *v * n);
        fs[keep++] = kv;
        kv += n;
    }
    fs[keep] = kv;
    if (keep) {
        // the loose edges that become face edges stop being loose
        uint32_t nl = 0;
        for (uint32_t e = 0; e < m->loose_count; e++) {
            bool on_face = false;
            for (uint32_t i = 0; i < keep && !on_face; i++) {
                uint32_t n = fs[i + 1] - fs[i];
                for (uint32_t k = 0; k < n && !on_face; k++) {
                    uint32_t a = fv[fs[i] + k], b = fv[fs[i] + (k + 1) % n];
                    on_face = (m->loose[e][0] == a && m->loose[e][1] == b) || (m->loose[e][0] == b && m->loose[e][1] == a);
                }
            }
            if (!on_face) memmove(m->loose[nl++], m->loose[e], sizeof m->loose[0]);
        }
        m->loose_count = nl;
        TopoBuild b;
        if (build_except(&b, m, NULL)) {
            for (uint32_t i = 0; i < keep; i++) {
                uint32_t n = fs[i + 1] - fs[i];
                uint32_t* ov = fv + fs[i];
                uint32_t rep = MT_NONE; // the face takes the slot and shading of a face next to it
                for (uint32_t k = 0; k < n && rep == MT_NONE; k++) {
                    uint32_t e = mesh_topo_find_edge(&t, ov[k], ov[(k + 1) % n]);
                    if (e != MT_NONE && mt_ecount(&t, e)) rep = t.lf[mt_eloop(&t, e, 0)];
                }
                for (uint32_t k = 0; k < n; k++) {
                    uint32_t v = ov[k];
                    ov[k] = b.copy_of[v];
                    // one boundary edge filled: only the far edge stays selected (the next F walks the hole)
                    b.out.vsel[ov[k]] = next_edge[0] == MT_NONE || v == next_edge[0] || v == next_edge[1];
                }
                tb_face(&b, rep, ov, NULL, n);
                r++;
            }
            tb_finish(&b, m);
        }
    } else if (nfsel >= 2 && !r) {
        // nothing to make over selected faces: they merge into one (Blender's dissolve_faces)
        mesh_topo_free(&t);
        r = mesh_dissolve_faces(m, false);
    }
out:
    free(fv);
    free(fs);
    free(cv);
    free(cs);
    free(used);
    free(mark);
    free(vadj);
    free(deg);
    free(sel_e);
    free(esel);
    free(fsel);
    mesh_topo_free(&t); // (again after the dissolve: it cleared it)
    return r;
}

uint32_t mesh_grid_fill(Mesh* m, const GridFillParams* p) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    uint32_t *buf = NULL, *starts = NULL;
    uint8_t* closed = NULL;
    uint32_t nc = esel ? edge_chains(m, &t, esel, &buf, &starts, &closed) : 0;
    uint32_t r = 0;
    if (nc == 1 && closed[0]) {
        uint32_t n = starts[1];
        if (n >= 4 && n % 2 == 0) {
            uint32_t* loop = malloc(sizeof *loop * n);
            memcpy(loop, buf, sizeof *loop * n);
            if (loop_needs_reverse(m, &t, loop, n))
                for (uint32_t i = 0; i < n / 2; i++) {
                    uint32_t tmp = loop[i];
                    loop[i] = loop[n - 1 - i];
                    loop[n - 1 - i] = tmp;
                }
            // the four sharpest corners (Blender's automatic span): when they split the loop into opposite sides of
            // equal length, the grid starts at the first and spans to the second; else a quarter of the loop
            uint32_t half = n / 2, start = 0, span = 0;
            {
                float* ang = malloc(sizeof *ang * n);
                uint32_t corner[4] = { 0, 0, 0, 0 };
                if (ang) {
                    for (uint32_t i = 0; i < n; i++)
                        ang[i] = mo_angle3(m->co[loop[(i + n - 1) % n]], m->co[loop[i]], m->co[loop[(i + 1) % n]]);
                    uint8_t* taken = calloc(n, 1);
                    for (int c = 0; c < 4 && taken; c++) {
                        float best = FLT_MAX;
                        for (uint32_t i = 0; i < n; i++)
                            if (!taken[i] && ang[i] < best - 1e-5f) {
                                best = ang[i];
                                corner[c] = i;
                            }
                        taken[corner[c]] = 1;
                    }
                    free(taken);
                    // in loop order
                    for (int a = 1; a < 4; a++)
                        for (int b2 = a; b2 > 0 && corner[b2] < corner[b2 - 1]; b2--) {
                            uint32_t tmp = corner[b2];
                            corner[b2] = corner[b2 - 1];
                            corner[b2 - 1] = tmp;
                        }
                    uint32_t s0 = corner[1] - corner[0], s1 = corner[2] - corner[1], s2 = corner[3] - corner[2];
                    uint32_t s3 = n - corner[3] + corner[0];
                    if (s0 == s2 && s1 == s3 && s0 > 0 && s1 > 0) {
                        start = corner[0];
                        span = s0;
                    }
                    free(ang);
                }
            }
            if (!span) span = half / 2;
            if (p && p->span > 0) span = (uint32_t)p->span;
            start = (start + (uint32_t)(p ? (p->offset % (int)n + (int)n) % (int)n : 0)) % n;
            if (span < 1) span = 1;
            if (span >= half) span = half - 1;
            uint32_t cols = span, rows = half - span; // sides: cols, rows, cols, rows
            // the boundary around a (rows+1) x (cols+1) grid: bottom, right, top (reversed), left (reversed)
            uint32_t* g = malloc(sizeof *g * (rows + 1) * (cols + 1));
            vec3* gp = malloc(sizeof *gp * (rows + 1) * (cols + 1));
            TopoBuild b;
            if (g && gp && build_except(&b, m, NULL)) {
#define GI(i, j) ((i) * (cols + 1) + (j))
                for (uint32_t j = 0; j <= cols; j++) g[GI(0, j)] = b.copy_of[loop[(start + j) % n]];
                for (uint32_t i = 0; i <= rows; i++) g[GI(i, cols)] = b.copy_of[loop[(start + cols + i) % n]];
                for (uint32_t j = 0; j <= cols; j++) g[GI(rows, cols - j)] = b.copy_of[loop[(start + cols + rows + j) % n]];
                for (uint32_t i = 0; i <= rows; i++) g[GI(rows - i, 0)] = b.copy_of[loop[(start + 2 * cols + rows + i) % n]];
                for (uint32_t i = 0; i <= rows; i++)
                    for (uint32_t j = 0; j <= cols; j++)
                        if (i == 0 || j == 0 || i == rows || j == cols) gp[GI(i, j)] = b.out.co[g[GI(i, j)]];
                // interior by a Coons patch of the four sides
                for (uint32_t i = 1; i < rows; i++)
                    for (uint32_t j = 1; j < cols; j++) {
                        float u = (float)j / (float)cols, v = (float)i / (float)rows;
                        vec3 lr = mo_lerp(gp[GI(i, 0)], gp[GI(i, cols)], u);
                        vec3 bt = mo_lerp(gp[GI(0, j)], gp[GI(rows, j)], v);
                        vec3 bil = v3_add(v3_add(v3_scale(gp[GI(0, 0)], (1 - u) * (1 - v)), v3_scale(gp[GI(0, cols)], u * (1 - v))),
                                          v3_add(v3_scale(gp[GI(rows, 0)], (1 - u) * v), v3_scale(gp[GI(rows, cols)], u * v)));
                        gp[GI(i, j)] = v3_sub(v3_add(lr, bt), bil);
                        uint32_t sv[4] = { loop[(start + j) % n], loop[(start + cols + i) % n],
                                           loop[(start + cols + rows + (cols - j)) % n], loop[(start + 2 * cols + rows + (rows - i)) % n] };
                        g[GI(i, j)] = tb_vert_new(&b, gp[GI(i, j)], sv, NULL, 4);
                    }
                uint32_t rep = MT_NONE;
                {
                    uint32_t e = mesh_topo_find_edge(&t, loop[0], loop[1]);
                    if (e != MT_NONE && mt_ecount(&t, e)) rep = t.lf[mt_eloop(&t, e, 0)];
                }
                for (uint32_t i = 0; i < rows; i++)
                    for (uint32_t j = 0; j < cols; j++) {
                        uint32_t q[4] = { g[GI(i, j)], g[GI(i, j + 1)], g[GI(i + 1, j + 1)], g[GI(i + 1, j)] };
                        tb_face(&b, rep, q, NULL, 4);
                        for (int c = 0; c < 4; c++) b.out.vsel[q[c]] = true;
                        r++;
                    }
#undef GI
                tb_finish(&b, m);
            }
            free(g);
            free(gp);
            free(loop);
        }
    }
    free(buf);
    free(starts);
    free(closed);
    free(esel);
    mesh_topo_free(&t);
    return r;
}

uint32_t mesh_bridge_loops(Mesh* m, const BridgeParams* p) {
    // selected faces go away and the boundaries of their regions become the loops (Blender bridges the holes they
    // leave); otherwise the chains of selected edges
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) return 0;
    uint32_t nfs = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nfs += fsel[f];
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) {
        free(fsel);
        return 0;
    }
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (esel && nfs)
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t c = mt_ecount(&t, e), s = 0;
            for (uint32_t k = 0; k < c; k++) s += fsel[t.lf[mt_eloop(&t, e, k)]];
            esel[e] = s == 1;
        }
    // Blender deletes them keeping the boundary: a selected face with an open edge (a lone face) stays
    for (uint32_t f = 0; nfs && f < m->face_count; f++) {
        if (!fsel[f]) continue;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++)
            if (mt_ecount(&t, t.le[l]) < 2) fsel[f] = 0;
    }
    uint32_t *buf = NULL, *starts = NULL;
    uint8_t* closed = NULL;
    uint32_t nc = esel ? edge_chains(m, &t, esel, &buf, &starts, &closed) : 0;
    uint32_t r = 0;
    if (nc >= 2) {
        TopoBuild b;
        if (build_except(&b, m, nfs ? fsel : NULL)) {
            for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[b.copy_of[v]] = false;
            for (uint32_t c = 0; c + 1 < nc; c += 2) {
                uint32_t na = starts[c + 1] - starts[c], nb = starts[c + 2] - starts[c + 1];
                if (na != nb || na < 2 || closed[c] != closed[c + 1]) continue;
                bool cl = closed[c] != 0;
                uint32_t* A = buf + starts[c];
                uint32_t* B = malloc(sizeof *B * nb);
                if (!B) continue;
                memcpy(B, buf + starts[c + 1], sizeof *B * nb);
                // B's direction and start: the alignment with the smallest total distance (both directions)
                uint32_t n = na, best_off = 0;
                bool best_rev = false;
                float best = FLT_MAX;
                for (int rev = 0; rev < 2; rev++)
                    for (uint32_t off = 0; off < (cl ? n : 1); off++) {
                        float d = 0.0f;
                        for (uint32_t i = 0; i < n; i++) {
                            uint32_t j = rev ? (off + n - i) % n : (off + i) % n;
                            if (!cl) j = rev ? n - 1 - i : i;
                            d += mo_dist(m->co[A[i]], m->co[B[j]]);
                        }
                        if (d < best - 1e-6f) {
                            best = d;
                            best_off = off;
                            best_rev = rev != 0;
                        }
                    }
                uint32_t* Bal = malloc(sizeof *Bal * n);
                for (uint32_t i = 0; i < n && Bal; i++) {
                    uint32_t j = best_rev ? (best_off + n - i) % n : (best_off + i) % n;
                    if (!cl) j = best_rev ? n - 1 - i : i;
                    if (cl && p->twist) j = (j + (uint32_t)((p->twist % (int)n + (int)n) % (int)n)) % n;
                    Bal[i] = B[j];
                }
                if (!Bal) {
                    free(B);
                    continue;
                }
                if (p->merge) {
                    // the loops collapse onto each other (at merge_factor between them)
                    for (uint32_t i = 0; i < n; i++) {
                        vec3 q = mo_lerp(m->co[A[i]], m->co[Bal[i]], p->merge_factor);
                        b.out.co[b.copy_of[A[i]]] = q;
                        b.out.co[b.copy_of[Bal[i]]] = q;
                    }
                    free(B);
                    free(Bal);
                    r++;
                    continue;
                }
                // rows of vertices: A, the cuts, B
                int cuts = p->cuts < 0 ? 0 : p->cuts;
                uint32_t rows = (uint32_t)cuts + 2;
                uint32_t* grid = malloc(sizeof *grid * n * rows);
                for (uint32_t i = 0; i < n && grid; i++) {
                    grid[i] = b.copy_of[A[i]];
                    grid[(rows - 1) * n + i] = b.copy_of[Bal[i]];
                    for (int k = 1; k <= cuts; k++) {
                        float tt = (float)k / (float)(cuts + 1);
                        uint32_t sv[2] = { A[i], Bal[i] };
                        float w[2] = { 1.0f - tt, tt };
                        grid[(uint32_t)k * n + i] = tb_vert_new(&b, mo_lerp(m->co[A[i]], m->co[Bal[i]], tt), sv, w, 2);
                    }
                }
                // winding: the first quad runs against A's faces on edge A0-A1
                bool flip = false;
                {
                    // against a face that stays on edge A0-A1 (or B0-B1); along a removed one if only that was there
                    bool found = false;
                    for (int side = 0; side < 2 && !found; side++) {
                        uint32_t a0 = side ? Bal[0] : A[0], a1 = side ? Bal[1] : A[1];
                        uint32_t e = mesh_topo_find_edge(&t, a0, a1);
                        if (e == MT_NONE) continue;
                        for (int pass = 0; pass < 2 && !found; pass++)
                            for (uint32_t k = 0; k < mt_ecount(&t, e) && !found; k++) {
                                uint32_t l = mt_eloop(&t, e, k);
                                bool removed = nfs && fsel[t.lf[l]];
                                if (removed != (pass == 1)) continue;
                                bool runs = mt_lv(&t, l) == a0;
                                flip = (runs != removed) != (side == 1);
                                found = true;
                            }
                    }
                }
                uint32_t rep = MT_NONE;
                {
                    uint32_t e = mesh_topo_find_edge(&t, A[0], A[1]);
                    if (e != MT_NONE && mt_ecount(&t, e)) rep = t.lf[mt_eloop(&t, e, 0)];
                }
                uint32_t segs = cl ? n : n - 1;
                for (uint32_t row = 0; row + 1 < rows && grid; row++)
                    for (uint32_t i = 0; i < segs; i++) {
                        uint32_t i2 = (i + 1) % n;
                        uint32_t q[4] = { grid[row * n + i], grid[row * n + i2], grid[(row + 1) * n + i2], grid[(row + 1) * n + i] };
                        if (flip) {
                            uint32_t tmp = q[1];
                            q[1] = q[3];
                            q[3] = tmp;
                        }
                        tb_face(&b, rep, q, NULL, 4);
                        for (int k = 0; k < 4; k++) b.out.vsel[q[k]] = true;
                        r++;
                    }
                free(grid);
                free(B);
                free(Bal);
            }
            tb_finish(&b, m);
        }
    }
    free(buf);
    free(starts);
    free(closed);
    free(esel);
    free(fsel);
    mesh_topo_free(&t);
    return r;
}

// ---------------------------------------------------------------------------
// Rip, split, separate, duplicate
// ---------------------------------------------------------------------------

uint32_t mesh_split(Mesh* m) {
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) return 0;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) n += fsel[f];
    if (!n) {
        free(fsel);
        return 0;
    }
    TopoBuild b;
    if (!tb_begin(&b, m)) {
        free(fsel);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[tb_vert_copy_once(&b, v)] = false;
    uint32_t* own = malloc(sizeof *own * (m->vert_count + 1));
    for (uint32_t v = 0; own && v < m->vert_count; v++) own[v] = MT_NONE;
    // vertices used by an unselected face keep their copy there; selected faces get new ones where they share
    uint8_t* shared = calloc(m->vert_count + 1, 1);
    for (uint32_t f = 0; shared && f < m->face_count; f++)
        if (!fsel[f])
            for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) shared[m->loops[l]] = 1;
    for (uint32_t f = 0; own && shared && f < m->face_count; f++) {
        if (!fsel[f]) {
            tb_face_copy(&b, f);
            continue;
        }
        uint32_t s = m->face_start[f], k = m->face_size[f];
        uint32_t* vv = malloc(sizeof *vv * k);
        if (!vv) continue;
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->loops[s + i];
            if (shared[v]) {
                if (own[v] == MT_NONE) own[v] = tb_vert_copy(&b, v);
                vv[i] = own[v];
            } else {
                vv[i] = b.copy_of[v];
            }
            b.out.vsel[vv[i]] = true;
        }
        tb_face(&b, f, vv, m->uv ? (const float(*)[2])(m->uv + s) : NULL, k);
        free(vv);
    }
    free(own);
    free(shared);
    free(fsel);
    tb_finish(&b, m);
    return n;
}

uint32_t mesh_rip(Mesh* m, vec3 side_point, vec3 view_dir) {
    (void)view_dir;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (!esel) {
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t nesel = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) nesel += esel[e];
    // per corner: the vertex it takes (MT_NONE: the original)
    uint32_t* take = malloc(sizeof *take * (m->loop_count + 1));
    uint8_t* newside = calloc(m->loop_count + 1, 1);
    uint32_t ripped = 0;
    uint32_t fe[256], ff[256];
    for (uint32_t l = 0; take && l < m->loop_count; l++) take[l] = MT_NONE;
    for (uint32_t v = 0; take && newside && v < m->vert_count; v++) {
        if (!m->vsel[v]) continue;
        uint32_t n = mesh_topo_vert_fan(&t, v, fe, ff, 256);
        if (n < 2) continue;
        // the fan's faces in two groups: split at the selected edges (edges mode) or at the two edges that best separate
        // the faces toward side_point (single vertex)
        int cuts[256], nc = 0;
        bool boundary = ff[n - 1] == MT_NONE;
        for (uint32_t i = 0; i < n; i++)
            if (esel[fe[i]]) cuts[nc++] = (int)i;
        vec3 sd = v3_sub(side_point, m->co[v]);
        if (nc == 0 && nesel == 0) {
            // single vertex: the faces whose middle lies toward the mouse take the new vertex
            uint32_t chosen = 0;
            for (uint32_t i = 0; i < n; i++) {
                if (ff[i] == MT_NONE) continue;
                vec3 c = v3_sub(mesh_face_center(m, ff[i]), m->co[v]);
                if (v3_dot(c, sd) > 0.0f) {
                    newside[i] = 1;
                    chosen++;
                }
            }
            if (!chosen || chosen == n - (boundary ? 1 : 0)) {
                memset(newside, 0, n);
                continue;
            }
        } else {
            if (nc < (boundary ? 1 : 2)) continue; // a chain end inside the mesh stays (it can't open)
            // groups between cuts; the group nearest the mouse takes the new vertex
            int grp[256];
            int g = 0;
            for (uint32_t i = 0; i < n; i++) {
                if (esel[fe[i]] && i > 0) g++;
                grp[i] = g;
            }
            if (!boundary && esel[fe[0]] == 0) // the first group wraps around to the last
                for (uint32_t i = 0; i < n; i++)
                    if (grp[i] == g) grp[i] = 0;
            int best_g = -1;
            float best = -FLT_MAX;
            for (uint32_t i = 0; i < n; i++) {
                if (ff[i] == MT_NONE) continue;
                vec3 c = v3_sub(mesh_face_center(m, ff[i]), m->co[v]);
                mo_normalize(&c);
                float d = v3_dot(c, sd);
                if (d > best) {
                    best = d;
                    best_g = grp[i];
                }
            }
            for (uint32_t i = 0; i < n; i++) newside[i] = ff[i] != MT_NONE && grp[i] == best_g;
        }
        // the corners of the chosen faces at v take a new vertex
        ripped++;
        for (uint32_t i = 0; i < n; i++) {
            if (!newside[i]) continue;
            uint32_t l = mesh_topo_face_loop(&t, ff[i], v);
            if (l != MT_NONE) take[l] = v; // marked: replaced below
        }
        memset(newside, 0, n);
    }
    uint32_t r = 0;
    if (ripped && take) {
        TopoBuild b;
        if (tb_begin(&b, m)) {
            uint32_t* nv = malloc(sizeof *nv * (m->vert_count + 1));
            for (uint32_t v = 0; v < m->vert_count; v++) {
                b.out.vsel[tb_vert_copy_once(&b, v)] = false;
                if (nv) nv[v] = MT_NONE;
            }
            for (uint32_t f = 0; nv && f < m->face_count; f++) {
                uint32_t s = m->face_start[f], k = m->face_size[f];
                bool any = false;
                for (uint32_t i = 0; i < k; i++) any = any || take[s + i] != MT_NONE;
                if (!any) {
                    tb_face_copy(&b, f);
                    continue;
                }
                uint32_t* vv = malloc(sizeof *vv * k);
                if (!vv) continue;
                for (uint32_t i = 0; i < k; i++) {
                    uint32_t v = m->loops[s + i];
                    if (take[s + i] != MT_NONE) {
                        if (nv[v] == MT_NONE) nv[v] = tb_vert_copy(&b, v);
                        vv[i] = nv[v];
                        b.out.vsel[vv[i]] = true;
                    } else {
                        vv[i] = b.copy_of[v];
                    }
                }
                tb_face(&b, f, vv, m->uv ? (const float(*)[2])(m->uv + s) : NULL, k);
                free(vv);
            }
            free(nv);
            tb_finish(&b, m);
            r = ripped;
        }
    }
    free(take);
    free(newside);
    free(esel);
    mesh_topo_free(&t);
    return r;
}

uint32_t mesh_separate_parts(const Mesh* m, int mode, uint32_t* part) {
    if (!m->face_count) return 0;
    if (mode == SEPARATE_SELECTED) {
        uint32_t sel = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            part[f] = mesh_face_selected(m, f) ? 1u : 0u;
            sel += part[f];
        }
        return sel && sel < m->face_count ? 2 : (sel ? 1 : 0);
    }
    if (mode == SEPARATE_MATERIAL) {
        uint32_t seen[TL_MAX_SLOTS] = { 0 }, n = 0;
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_mat ? m->face_mat[f] : 0;
            if (s >= TL_MAX_SLOTS) s = TL_MAX_SLOTS - 1;
            if (!seen[s]) seen[s] = ++n;
            part[f] = seen[s] - 1;
        }
        return n;
    }
    // loose parts: faces sharing vertices
    uint32_t* parent = malloc(sizeof *parent * (m->vert_count + 1));
    if (!parent) return 0;
    for (uint32_t v = 0; v < m->vert_count; v++) parent[v] = v;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f];
        uint32_t a = uf_find(parent, m->loops[s]);
        for (uint32_t i = 1; i < m->face_size[f]; i++) {
            uint32_t b = uf_find(parent, m->loops[s + i]);
            if (a != b) parent[b] = a;
        }
    }
    uint32_t* id = malloc(sizeof *id * (m->vert_count + 1));
    uint32_t n = 0;
    for (uint32_t v = 0; id && v < m->vert_count; v++) id[v] = MT_NONE;
    for (uint32_t f = 0; id && f < m->face_count; f++) {
        uint32_t root = uf_find(parent, m->loops[m->face_start[f]]);
        if (id[root] == MT_NONE) id[root] = n++;
        part[f] = id[root];
    }
    free(id);
    free(parent);
    return n;
}

uint32_t mesh_separate_extract(Mesh* m, const uint32_t* part, uint32_t which, Mesh* out) {
    // out: the faces of `which` (their vertices only); m keeps the others
    uint8_t* take = calloc(m->face_count + 1, 1);
    if (!take) return 0;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        take[f] = part[f] == which;
        n += take[f];
    }
    if (!n) {
        free(take);
        return 0;
    }
    TopoBuild b;
    if (tb_begin(&b, m)) {
        for (uint32_t f = 0; f < m->face_count; f++)
            if (take[f]) tb_face_copy(&b, f);
        Mesh tmp;
        mesh_reset(&tmp);
        tb_finish(&b, &tmp);
        mesh_free(out);
        *out = tmp;
        out->used = true;
        mesh_select_all(out, false);
    }
    TopoBuild k;
    if (tb_begin(&k, m)) {
        for (uint32_t f = 0; f < m->face_count; f++)
            if (!take[f]) tb_face_copy(&k, f);
        tb_finish(&k, m);
    }
    free(take);
    return n;
}

uint32_t mesh_duplicate(Mesh* m) {
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (!fsel || !esel) {
        free(fsel);
        free(esel);
        return 0;
    }
    uint32_t nf = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nf += fsel[f];
    TopoBuild b;
    if (!build_except(&b, m, NULL)) {
        free(fsel);
        free(esel);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[b.copy_of[v]] = false;
    uint32_t* dup = malloc(sizeof *dup * (m->vert_count + 1));
    for (uint32_t v = 0; dup && v < m->vert_count; v++) dup[v] = MT_NONE;
    uint32_t made = 0;
    for (uint32_t f = 0; dup && f < m->face_count; f++) {
        if (!fsel[f]) continue;
        uint32_t s = m->face_start[f], k = m->face_size[f];
        uint32_t* vv = malloc(sizeof *vv * k);
        if (!vv) continue;
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->loops[s + i];
            if (dup[v] == MT_NONE) dup[v] = tb_vert_copy(&b, v);
            vv[i] = dup[v];
            b.out.vsel[vv[i]] = true;
        }
        tb_face(&b, f, vv, m->uv ? (const float(*)[2])(m->uv + s) : NULL, k);
        free(vv);
        made++;
    }
    // selected edges outside the selected faces come along as loose edges; lone selected vertices too
    MeshTopo t;
    if (dup && mesh_topo_build(&t, m)) {
        for (uint32_t e = 0; e < m->edge_count; e++) {
            if (!esel[e]) continue;
            bool in_face = false;
            for (uint32_t k = 0; k < mt_ecount(&t, e) && !in_face; k++) in_face = fsel[t.lf[mt_eloop(&t, e, k)]];
            if (in_face) continue;
            for (int k = 0; k < 2; k++) {
                uint32_t v = m->edges[e][k];
                if (dup[v] == MT_NONE) dup[v] = tb_vert_copy(&b, v);
                b.out.vsel[dup[v]] = true;
            }
            mesh_add_loose_edge(&b.out, dup[m->edges[e][0]], dup[m->edges[e][1]]);
            made++;
        }
        mesh_topo_free(&t);
    }
    free(dup);
    free(fsel);
    free(esel);
    if (!made) {
        tb_abort(&b);
        return 0;
    }
    tb_finish(&b, m);
    return made;
}

// ---------------------------------------------------------------------------
// Spin, poke, triangulate, tris to quads
// ---------------------------------------------------------------------------

static vec3 rotate_about(vec3 p, vec3 c, vec3 axis, float ang) {
    mat4 r = mat4_rot_axis(axis, ang);
    return v3_add(c, mat4_mul_dir(r, v3_sub(p, c)));
}

uint32_t mesh_spin(Mesh* m, const SpinParams* p) {
    vec3 axis = p->axis;
    if (mo_normalize(&axis) < 1e-9f || p->steps < 1) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint8_t* esel = mesh_selected_edges_mask(m);
    uint32_t r = 0;
    if (!fsel || !esel) {
        free(fsel);
        free(esel);
        mesh_topo_free(&t);
        return 0;
    }
    uint32_t nf = 0;
    for (uint32_t f = 0; f < m->face_count; f++) nf += fsel[f];
    // the profile edges: the boundary of the selected faces, or the selected edges
    uint8_t* prof = calloc(m->edge_count + 1, 1);
    for (uint32_t e = 0; prof && e < m->edge_count; e++) {
        if (!esel[e]) continue;
        uint32_t c = mt_ecount(&t, e), s = 0;
        for (uint32_t k = 0; k < c; k++) s += fsel[t.lf[mt_eloop(&t, e, k)]];
        prof[e] = nf ? s == 1 : 1;
    }
    bool full = fabsf(fabsf(p->angle) - 2.0f * TL_PI) < 1e-4f;
    int rings = p->steps + (full && !p->dupli ? 0 : 1);
    TopoBuild b;
    uint32_t V = m->vert_count;
    uint32_t* ring = malloc(sizeof *ring * (size_t)V * (size_t)(rings + 1));
    if (prof && ring && build_except(&b, m, NULL)) {
        for (uint32_t v = 0; v < V; v++) {
            ring[v] = b.copy_of[v];
            b.out.vsel[ring[v]] = false;
        }
        for (int k = 1; k < rings; k++)
            for (uint32_t v = 0; v < V; v++) {
                ring[(size_t)k * V + v] = MT_NONE;
                if (!m->vsel[v]) continue;
                vec3 q = rotate_about(m->co[v], p->center, axis, -p->angle * (float)k / (float)p->steps); // clockwise, as Blender
                ring[(size_t)k * V + v] = tb_vert_new(&b, q, &v, NULL, 1);
            }
        if (full && !p->dupli)
            for (uint32_t v = 0; v < V; v++) ring[(size_t)rings * V + v] = ring[v];
        int last = full && !p->dupli ? rings : rings - 1;
        if (!p->dupli) {
            for (uint32_t e = 0; e < m->edge_count; e++) {
                if (!prof[e]) continue;
                uint32_t a = m->edges[e][0], c = m->edges[e][1];
                // the quad winding follows the selected face using the edge (or any face)
                bool fwd = true;
                for (uint32_t k = 0; k < mt_ecount(&t, e); k++) {
                    uint32_t l = mt_eloop(&t, e, k);
                    if (!nf || fsel[t.lf[l]]) fwd = mt_lv(&t, l) == a;
                }
                uint32_t rep = mt_ecount(&t, e) ? t.lf[mt_eloop(&t, e, 0)] : MT_NONE;
                for (int k = 0; k < last; k++) {
                    uint32_t a0 = ring[(size_t)k * V + a], c0 = ring[(size_t)k * V + c];
                    uint32_t a1 = ring[(size_t)(k + 1) * V + a], c1 = ring[(size_t)(k + 1) * V + c];
                    if (a0 == MT_NONE || c0 == MT_NONE || a1 == MT_NONE || c1 == MT_NONE) continue;
                    uint32_t q[4] = { a0, c0, c1, a1 };
                    if (!fwd) {
                        q[0] = c0;
                        q[1] = a0;
                        q[2] = a1;
                        q[3] = c1;
                    }
                    if (p->angle < 0.0f) {
                        uint32_t tmp = q[1];
                        q[1] = q[3];
                        q[3] = tmp;
                    }
                    tb_face(&b, rep, q, NULL, 4);
                    r++;
                }
            }
        }
        // the end: the selected faces copied at the last ring (dupli: every ring)
        if (nf && !(full && !p->dupli))
            for (int k = p->dupli ? 1 : rings - 1; k < rings; k++)
                for (uint32_t f = 0; f < m->face_count; f++) {
                    if (!fsel[f]) continue;
                    uint32_t s = m->face_start[f], n = m->face_size[f];
                    uint32_t* vv = malloc(sizeof *vv * n);
                    if (!vv) continue;
                    for (uint32_t i = 0; i < n; i++) vv[i] = ring[(size_t)k * V + m->loops[s + i]];
                    tb_face(&b, f, vv, m->uv ? (const float(*)[2])(m->uv + s) : NULL, n);
                    free(vv);
                    r++;
                }
        // the last ring is the selection
        int sel_ring = full && !p->dupli ? 0 : rings - 1;
        for (uint32_t v = 0; v < V; v++)
            if (m->vsel[v] && ring[(size_t)sel_ring * V + v] != MT_NONE) b.out.vsel[ring[(size_t)sel_ring * V + v]] = true;
        tb_finish(&b, m);
    }
    free(ring);
    free(prof);
    free(fsel);
    free(esel);
    mesh_topo_free(&t);
    return r;
}

uint32_t mesh_poke(Mesh* m, float offset) {
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) return 0;
    TopoBuild b;
    if (!build_except(&b, m, fsel)) {
        free(fsel);
        return 0;
    }
    uint32_t made = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        // Blender's Weighted Median: corners weighted by the lengths of their two edges
        vec3 c = v3(0, 0, 0);
        float wt = 0.0f;
        for (uint32_t i = 0; i < n; i++) {
            vec3 p0 = m->co[m->loops[s + (i + n - 1) % n]], p1 = m->co[m->loops[s + i]], p2 = m->co[m->loops[s + (i + 1) % n]];
            float w = mo_dist(p0, p1) + mo_dist(p1, p2);
            c = mo_madd(c, p1, w);
            wt += w;
        }
        c = wt > 0.0f ? v3_scale(c, 1.0f / wt) : mesh_face_center(m, f);
        c = mo_madd(c, mesh_face_normal(m, f), offset);
        float* w = malloc(sizeof *w * n);
        if (w) mesh_face_interp_weights(m, f, c, w);
        uint32_t cv = tb_vert_new(&b, c, m->loops + s, w, n);
        free(w);
        float cuv[2];
        mesh_face_uv_at(m, f, c, cuv);
        b.out.vsel[cv] = true;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t j = (i + 1) % n;
            uint32_t tri[3] = { b.copy_of[m->loops[s + i]], b.copy_of[m->loops[s + j]], cv };
            float uv[3][2] = { { m->uv ? m->uv[s + i][0] : 0, m->uv ? m->uv[s + i][1] : 0 },
                               { m->uv ? m->uv[s + j][0] : 0, m->uv ? m->uv[s + j][1] : 0 },
                               { cuv[0], cuv[1] } };
            tb_face(&b, f, tri, (const float(*)[2])uv, 3);
            b.out.vsel[tri[0]] = b.out.vsel[tri[1]] = true;
            made++;
        }
    }
    free(fsel);
    tb_finish(&b, m);
    return made;
}

// BLI_polyfill_beautify_quad_rotate_calc: negative when the (1-3) diagonal beats the current (2-4) one
static float beauty_quad(const float v1[2], const float v2[2], const float v3[2], const float v4[2]) {
    const float eps = 1e-12f;
#define CROSS2(a, b, c) (((b)[0] - (a)[0]) * ((c)[1] - (a)[1]) - ((b)[1] - (a)[1]) * ((c)[0] - (a)[0]))
#define LEN2(a, b) sqrtf(((a)[0] - (b)[0]) * ((a)[0] - (b)[0]) + ((a)[1] - (b)[1]) * ((a)[1] - (b)[1]))
    float a234 = CROSS2(v2, v3, v4), a241 = CROSS2(v2, v4, v1), a123 = CROSS2(v1, v2, v3), a134 = CROSS2(v1, v3, v4);
    if ((a123 >= 0.0f) != (a134 >= 0.0f)) return FLT_MAX;
    if (fabsf(a123) <= eps || fabsf(a134) <= eps) return FLT_MAX;
    if ((a234 >= 0.0f) != (a241 >= 0.0f)) return -FLT_MAX;
    if (fabsf(a234) <= eps || fabsf(a241) <= eps) return -FLT_MAX;
    float l12 = LEN2(v1, v2), l23 = LEN2(v2, v3), l34 = LEN2(v3, v4), l41 = LEN2(v4, v1), l13 = LEN2(v1, v3), l24 = LEN2(v2, v4);
    float f24 = fabsf(a234) / (l23 + l34 + l24) + fabsf(a241) / (l41 + l12 + l24);
    float f13 = fabsf(a123) / (l12 + l23 + l13) + fabsf(a134) / (l34 + l41 + l13);
#undef CROSS2
#undef LEN2
    return f24 - f13;
}

static void to_2d(vec3 no, const vec3* pts, uint32_t n, float (*out)[2]) {
    vec3 ax = fabsf(no.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0);
    vec3 u = v3_cross(no, ax);
    mo_normalize(&u);
    vec3 v = v3_cross(no, u);
    for (uint32_t i = 0; i < n; i++) {
        out[i][0] = v3_dot(pts[i], u);
        out[i][1] = v3_dot(pts[i], v);
    }
}

// Ear clipping of a simple polygon (2D, counter-clockwise), then beauty edge flips; tris: 3*(n-2) corner indices.
static void polyfill_beauty(const float (*p)[2], uint32_t n, uint32_t* tris) {
    uint32_t* idx = malloc(sizeof *idx * n);
    if (!idx) return;
    for (uint32_t i = 0; i < n; i++) idx[i] = i;
    uint32_t cnt = n, nt = 0;
    uint32_t guard = 0;
    while (cnt > 3 && guard++ < n * n) {
        bool clipped = false;
        for (uint32_t i = 0; i < cnt && !clipped; i++) {
            uint32_t a = idx[(i + cnt - 1) % cnt], b = idx[i], c = idx[(i + 1) % cnt];
            float cr = (p[b][0] - p[a][0]) * (p[c][1] - p[a][1]) - (p[b][1] - p[a][1]) * (p[c][0] - p[a][0]);
            if (cr <= 0.0f) continue; // reflex
            bool inside = false;
            for (uint32_t k = 0; k < cnt && !inside; k++) {
                uint32_t q = idx[k];
                if (q == a || q == b || q == c) continue;
                float d1 = (p[b][0] - p[a][0]) * (p[q][1] - p[a][1]) - (p[b][1] - p[a][1]) * (p[q][0] - p[a][0]);
                float d2 = (p[c][0] - p[b][0]) * (p[q][1] - p[b][1]) - (p[c][1] - p[b][1]) * (p[q][0] - p[b][0]);
                float d3 = (p[a][0] - p[c][0]) * (p[q][1] - p[c][1]) - (p[a][1] - p[c][1]) * (p[q][0] - p[c][0]);
                inside = d1 >= 0 && d2 >= 0 && d3 >= 0;
            }
            if (inside) continue;
            tris[nt * 3] = a;
            tris[nt * 3 + 1] = b;
            tris[nt * 3 + 2] = c;
            nt++;
            memmove(idx + i, idx + i + 1, sizeof *idx * (cnt - i - 1));
            cnt--;
            clipped = true;
        }
        if (!clipped) break;
    }
    // what's left (degenerate polygons included) as a fan
    for (uint32_t i = 1; i + 1 < cnt; i++) {
        tris[nt * 3] = idx[0];
        tris[nt * 3 + 1] = idx[i];
        tris[nt * 3 + 2] = idx[i + 1];
        nt++;
    }
    free(idx);
    // beauty: flip the shared edge of two triangles when the other diagonal is better
    for (int pass = 0; pass < 8; pass++) {
        bool flipped = false;
        for (uint32_t i = 0; i < nt; i++)
            for (uint32_t j = i + 1; j < nt; j++) {
                // shared edge (a, b) with opposite corners c (in i) and d (in j)
                for (int ea = 0; ea < 3; ea++) {
                    uint32_t a = tris[i * 3 + ea], b = tris[i * 3 + (ea + 1) % 3], c = tris[i * 3 + (ea + 2) % 3];
                    int eb = -1;
                    for (int k = 0; k < 3; k++)
                        if (tris[j * 3 + k] == b && tris[j * 3 + (k + 1) % 3] == a) eb = k;
                    if (eb < 0) continue;
                    // the edge must be a diagonal (not a polygon side)
                    if ((a + 1) % n == b || (b + 1) % n == a) continue;
                    uint32_t d = tris[j * 3 + (eb + 2) % 3];
                    // quad c, a, d, b with current diagonal a-b (2-4 in Blender's naming: v1=c v2=a v3=d v4=b)
                    if (beauty_quad(p[c], p[a], p[d], p[b]) < -1e-6f) {
                        tris[i * 3] = c;
                        tris[i * 3 + 1] = a;
                        tris[i * 3 + 2] = d;
                        tris[j * 3] = d;
                        tris[j * 3 + 1] = b;
                        tris[j * 3 + 2] = c;
                        flipped = true;
                    }
                    break;
                }
            }
        if (!flipped) break;
    }
}

uint32_t mesh_triangulate(Mesh* m) {
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) return 0;
    uint32_t todo = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (m->face_size[f] <= 3) fsel[f] = 0;
        todo += fsel[f];
    }
    if (!todo) {
        free(fsel);
        return 0;
    }
    TopoBuild b;
    if (!build_except(&b, m, fsel)) {
        free(fsel);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[b.copy_of[v]] = m->vsel[v];
    uint32_t made = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!fsel[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3* pts = malloc(sizeof *pts * n);
        float (*p2)[2] = malloc(sizeof *p2 * n);
        uint32_t* tris = malloc(sizeof *tris * 3 * (n - 2));
        if (!pts || !p2 || !tris) {
            free(pts);
            free(p2);
            free(tris);
            continue;
        }
        for (uint32_t i = 0; i < n; i++) pts[i] = m->co[m->loops[s + i]];
        to_2d(mesh_face_normal(m, f), pts, n, p2);
        if (n == 4) {
            // Beauty: the (1-3) diagonal when it beats (2-4)
            if (beauty_quad(p2[0], p2[1], p2[2], p2[3]) < 0.0f) {
                uint32_t t2[6] = { 0, 1, 2, 0, 2, 3 };
                memcpy(tris, t2, sizeof t2);
            } else {
                uint32_t t2[6] = { 1, 2, 3, 1, 3, 0 };
                memcpy(tris, t2, sizeof t2);
            }
        } else {
            polyfill_beauty((const float(*)[2])p2, n, tris);
        }
        for (uint32_t k = 0; k < n - 2; k++) {
            uint32_t tv[3];
            float uv[3][2];
            for (int c = 0; c < 3; c++) {
                uint32_t i = tris[k * 3 + c];
                tv[c] = b.copy_of[m->loops[s + i]];
                uv[c][0] = m->uv ? m->uv[s + i][0] : 0.0f;
                uv[c][1] = m->uv ? m->uv[s + i][1] : 0.0f;
            }
            tb_face(&b, f, tv, (const float(*)[2])uv, 3);
            made++;
        }
        free(pts);
        free(p2);
        free(tris);
    }
    free(fsel);
    tb_finish(&b, m);
    return made;
}

uint32_t mesh_tris_to_quads(Mesh* m, float face_threshold, float shape_threshold) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    if (!fsel) {
        mesh_topo_free(&t);
        return 0;
    }
    // candidate edges between two selected triangles, by error (normal angle + how far the quad's corners are from
    // right angles), joined greedily
    typedef struct Cand {
        uint32_t e;
        float err;
    } Cand;
    Cand* cand = malloc(sizeof *cand * (m->edge_count + 1));
    uint32_t nc = 0;
    for (uint32_t e = 0; cand && e < m->edge_count; e++) {
        if (mt_ecount(&t, e) != 2) continue;
        uint32_t l1 = mt_eloop(&t, e, 0), l2 = mt_eloop(&t, e, 1);
        uint32_t f1 = t.lf[l1], f2 = t.lf[l2];
        if (!fsel[f1] || !fsel[f2] || m->face_size[f1] != 3 || m->face_size[f2] != 3) continue;
        if (mesh_edge_sharp(m, e) || mesh_edge_seam(m, e)) {
            // Blender joins across seams/sharp edges only with their compare options; off by default (they join)
        }
        float fa = mo_angle(mesh_face_normal(m, f1), mesh_face_normal(m, f2));
        if (fa > face_threshold) continue;
        // the quad: l1's vertex, the opposite corner of f2, l1's next vertex, the opposite corner of f1
        uint32_t a = mt_lv(&t, l1), c = mt_lv(&t, mt_lnext(&t, l1));
        uint32_t d = mt_lv(&t, mt_lprev(&t, l1));
        uint32_t bq = mt_lv(&t, mt_lprev(&t, l2));
        vec3 q[4] = { m->co[a], m->co[bq], m->co[c], m->co[d] };
        float shape = 0.0f;
        bool convex = true;
        vec3 nn = v3_add(mesh_face_normal(m, f1), mesh_face_normal(m, f2));
        for (int i = 0; i < 4; i++) {
            vec3 p0 = q[(i + 3) % 4], p1 = q[i], p2 = q[(i + 1) % 4];
            float ang = mo_angle3(p0, p1, p2);
            shape += fabsf(ang - TL_PI / 2.0f);
            if (v3_dot(v3_cross(v3_sub(p2, p1), v3_sub(p0, p1)), nn) < 0.0f) convex = false;
        }
        shape /= 4.0f;
        if (!convex || shape > shape_threshold) continue;
        cand[nc].e = e;
        cand[nc].err = fa / (face_threshold > 0 ? face_threshold : 1) + shape / (shape_threshold > 0 ? shape_threshold : 1);
        nc++;
    }
    for (uint32_t i = 1; i < nc; i++)
        for (uint32_t j = i; j > 0 && cand[j].err < cand[j - 1].err; j--) {
            Cand tmp = cand[j];
            cand[j] = cand[j - 1];
            cand[j - 1] = tmp;
        }
    uint8_t* used = calloc(m->face_count + 1, 1);
    uint8_t* join = calloc(m->edge_count + 1, 1);
    uint32_t joined = 0;
    for (uint32_t i = 0; i < nc && used && join; i++) {
        uint32_t e = cand[i].e;
        uint32_t f1 = t.lf[mt_eloop(&t, e, 0)], f2 = t.lf[mt_eloop(&t, e, 1)];
        if (used[f1] || used[f2]) continue;
        used[f1] = used[f2] = 1;
        join[e] = 1;
        joined++;
    }
    uint32_t r = 0;
    if (joined) {
        uint32_t* group = malloc(sizeof *group * (m->face_count + 1));
        if (group) {
            group_faces(m, &t, join, group);
            r = merge_groups(m, &t, group, NULL);
            free(group);
            // merged faces are selected; keep the rest of the selection
        }
    }
    free(cand);
    free(used);
    free(join);
    free(fsel);
    mesh_topo_free(&t);
    return r ? joined : 0;
}

// ---------------------------------------------------------------------------
// Subdivide
// ---------------------------------------------------------------------------

uint32_t mesh_subdivide(Mesh* m, int cuts, float smoothness) {
    if (cuts < 1) return 0;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* esel = mesh_selected_edges_mask(m);
    vec3* vno = malloc(sizeof *vno * (m->vert_count + 1));
    if (!esel || !vno) {
        free(esel);
        free(vno);
        mesh_topo_free(&t);
        return 0;
    }
    mesh_vertex_normals(m, vno);
    uint32_t nsel = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) nsel += esel[e];
    if (!nsel) {
        free(esel);
        free(vno);
        mesh_topo_free(&t);
        return 0;
    }
    TopoBuild b;
    if (!tb_begin(&b, m)) {
        free(esel);
        free(vno);
        mesh_topo_free(&t);
        return 0;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) b.out.vsel[tb_vert_copy_once(&b, v)] = m->vsel[v];
    // cut vertices of each selected edge, from edges[e][0]
    uint32_t* ev = malloc(sizeof *ev * (size_t)(m->edge_count + 1) * (size_t)cuts);
    for (uint32_t e = 0; ev && e < m->edge_count; e++) {
        if (!esel[e]) continue;
        uint32_t a = m->edges[e][0], c = m->edges[e][1];
        for (int k = 0; k < cuts; k++) {
            float tt = (float)(k + 1) / (float)(cuts + 1);
            vec3 p = mo_lerp(m->co[a], m->co[c], tt);
            if (smoothness != 0.0f) {
                // along the vertex normals, as a cubic through the ends (subdivide's smooth)
                vec3 d = v3_sub(m->co[c], m->co[a]);
                float len = v3_len(d);
                vec3 ta = v3_sub(d, v3_scale(vno[a], v3_dot(d, vno[a]))), tb = v3_sub(d, v3_scale(vno[c], v3_dot(d, vno[c])));
                mo_normalize(&ta);
                mo_normalize(&tb);
                ta = v3_scale(ta, len);
                tb = v3_scale(tb, len);
                float t2 = tt * tt, t3 = t2 * tt;
                vec3 h = v3_add(v3_add(v3_scale(m->co[a], 2 * t3 - 3 * t2 + 1), v3_scale(ta, t3 - 2 * t2 + tt)),
                                v3_add(v3_scale(m->co[c], -2 * t3 + 3 * t2), v3_scale(tb, t3 - t2)));
                p = mo_lerp(p, h, smoothness);
            }
            uint32_t sv[2] = { a, c };
            float w[2] = { 1.0f - tt, tt };
            ev[(size_t)e * cuts + k] = tb_vert_new(&b, p, sv, w, 2);
            b.out.vsel[ev[(size_t)e * cuts + k]] = true;
            tb_edge_from(&b, k == 0 ? b.copy_of[a] : ev[(size_t)e * cuts + k - 1], ev[(size_t)e * cuts + k], e);
        }
        tb_edge_from(&b, ev[(size_t)e * cuts + cuts - 1], b.copy_of[c], e);
    }
    uint32_t made = 0;
    // the cut points of face edge k (from corner k to corner k+1), in the face's direction
#define EPT(f_s, k, i, n_) (esel[t.le[(f_s) + (k)]] ? ev[(size_t)t.le[(f_s) + (k)] * cuts + (m->edges[t.le[(f_s) + (k)]][0] == m->loops[(f_s) + (k)] ? (i) : cuts - 1 - (i))] : MT_NONE)
    for (uint32_t f = 0; ev && f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        uint32_t ncut = 0;
        for (uint32_t k = 0; k < n; k++) ncut += esel[t.le[s + k]];
        if (!ncut) {
            tb_face_copy(&b, f);
            continue;
        }
        // corners in face order (with the UV of a corner from the face)
        if (n == 4 && ncut == 4) {
            // grid: (cuts+2) x (cuts+2) points
            uint32_t N = (uint32_t)cuts + 2;
            uint32_t* g = malloc(sizeof *g * N * N);
            if (!g) continue;
#define G(i, j) g[(i) * N + (j)]
            for (uint32_t j = 0; j < N; j++) {
                G(0, j) = j == 0 ? b.copy_of[m->loops[s]] : j == N - 1 ? b.copy_of[m->loops[s + 1]] : EPT(s, 0, j - 1, n);
                G(N - 1, N - 1 - j) = j == 0 ? b.copy_of[m->loops[s + 2]] : j == N - 1 ? b.copy_of[m->loops[s + 3]] : EPT(s, 2, j - 1, n);
            }
            for (uint32_t i = 1; i + 1 < N; i++) {
                G(i, N - 1) = EPT(s, 1, i - 1, n);
                G(N - 1 - i, 0) = EPT(s, 3, i - 1, n);
            }
            for (uint32_t i = 1; i + 1 < N; i++)
                for (uint32_t j = 1; j + 1 < N; j++) {
                    float u = (float)j / (float)(N - 1), v = (float)i / (float)(N - 1);
                    vec3 lr = mo_lerp(b.out.co[G(i, 0)], b.out.co[G(i, N - 1)], u);
                    vec3 bt = mo_lerp(b.out.co[G(0, j)], b.out.co[G(N - 1, j)], v);
                    vec3 bil = v3_add(v3_add(v3_scale(b.out.co[G(0, 0)], (1 - u) * (1 - v)), v3_scale(b.out.co[G(0, N - 1)], u * (1 - v))),
                                      v3_add(v3_scale(b.out.co[G(N - 1, 0)], (1 - u) * v), v3_scale(b.out.co[G(N - 1, N - 1)], u * v)));
                    vec3 p = v3_sub(v3_add(lr, bt), bil);
                    float w[4] = { (1 - u) * (1 - v), u * (1 - v), u * v, (1 - u) * v };
                    G(i, j) = tb_vert_new(&b, p, m->loops + s, w, 4);
                    b.out.vsel[G(i, j)] = true;
                }
            for (uint32_t i = 0; i + 1 < N; i++)
                for (uint32_t j = 0; j + 1 < N; j++) {
                    uint32_t q[4] = { G(i, j), G(i, j + 1), G(i + 1, j + 1), G(i + 1, j) };
                    float uv[4][2];
                    for (int c = 0; c < 4; c++) mesh_face_uv_at(m, f, b.out.co[q[c]], uv[c]);
                    tb_face(&b, f, q, (const float(*)[2])uv, 4);
                    made++;
                }
#undef G
            free(g);
            continue;
        }
        if (n == 4 && ncut == 2 && esel[t.le[s]] == esel[t.le[s + 2]]) {
            // two opposite edges: straight cuts across
            int k0 = esel[t.le[s]] ? 0 : 1;
            uint32_t c0 = m->loops[s + k0], c1 = m->loops[s + k0 + 1], c2 = m->loops[s + (k0 + 2) % 4], c3 = m->loops[s + (k0 + 3) % 4];
            uint32_t prevA = b.copy_of[c0], prevB = b.copy_of[c3];
            for (int i = 0; i <= cuts; i++) {
                uint32_t na = i < cuts ? EPT(s, k0, i, n) : b.copy_of[c1];
                uint32_t nb = i < cuts ? EPT(s, (k0 + 2) % 4, cuts - 1 - i, n) : b.copy_of[c2];
                uint32_t q[4] = { prevA, na, nb, prevB };
                float uv[4][2];
                for (int c = 0; c < 4; c++) mesh_face_uv_at(m, f, b.out.co[q[c]], uv[c]);
                tb_face(&b, f, q, (const float(*)[2])uv, 4);
                made++;
                prevA = na;
                prevB = nb;
            }
            continue;
        }
        if (n == 3 && ncut == 3 && cuts == 1) {
            uint32_t a = b.copy_of[m->loops[s]], c = b.copy_of[m->loops[s + 1]], d = b.copy_of[m->loops[s + 2]];
            uint32_t ab = EPT(s, 0, 0, n), bc = EPT(s, 1, 0, n), ca = EPT(s, 2, 0, n);
            uint32_t tris[4][3] = { { a, ab, ca }, { ab, c, bc }, { ca, bc, d }, { ab, bc, ca } };
            for (int k = 0; k < 4; k++) {
                float uv[3][2];
                for (int q = 0; q < 3; q++) mesh_face_uv_at(m, f, b.out.co[tris[k][q]], uv[q]);
                tb_face(&b, f, tris[k], (const float(*)[2])uv, 3);
                made++;
            }
            continue;
        }
        // other patterns: the cut points join the face's boundary (an n-gon), as Blender when no pattern matches
        uint32_t total = n + ncut * (uint32_t)cuts;
        uint32_t* vv = malloc(sizeof *vv * total);
        float (*uv)[2] = malloc(sizeof *uv * total);
        if (!vv || !uv) {
            free(vv);
            free(uv);
            continue;
        }
        uint32_t k2 = 0;
        for (uint32_t k = 0; k < n; k++) {
            vv[k2] = b.copy_of[m->loops[s + k]];
            uv[k2][0] = m->uv ? m->uv[s + k][0] : 0;
            uv[k2][1] = m->uv ? m->uv[s + k][1] : 0;
            k2++;
            if (esel[t.le[s + k]])
                for (int i = 0; i < cuts; i++) {
                    vv[k2] = EPT(s, k, i, n);
                    mesh_face_uv_at(m, f, b.out.co[vv[k2]], uv[k2]);
                    k2++;
                }
        }
        tb_face(&b, f, vv, (const float(*)[2])uv, k2);
        made++;
        free(vv);
        free(uv);
    }
#undef EPT
    free(ev);
    free(esel);
    free(vno);
    mesh_topo_free(&t);
    tb_finish(&b, m);
    return made;
}

// ---------------------------------------------------------------------------
// Edge data, normals
// ---------------------------------------------------------------------------

static uint32_t edge_values_set(Mesh* m, float value, bool relative, bool crease) {
    uint8_t* esel = mesh_selected_edges_mask(m);
    if (!esel) return 0;
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) n += esel[e];
    float* a = n ? mesh_edge_values(m, crease) : NULL;
    uint32_t changed = 0;
    for (uint32_t e = 0; a && e < m->edge_count; e++) {
        if (!esel[e]) continue;
        float nv = clampf(relative ? a[e] + value : value, 0.0f, 1.0f);
        if (nv != a[e]) {
            a[e] = nv;
            changed++;
        }
    }
    free(esel);
    if (changed) {
        m->overlay_dirty = true;
        m->revision++;
    }
    return changed;
}

uint32_t mesh_edge_crease_set(Mesh* m, float value, bool relative) { return edge_values_set(m, value, relative, true); }
uint32_t mesh_edge_bweight_set(Mesh* m, float value, bool relative) { return edge_values_set(m, value, relative, false); }

float mesh_edge_values_mean(const Mesh* m, bool crease) {
    float sum = 0.0f;
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!mesh_edge_selected(m, e)) continue;
        sum += crease ? mesh_edge_crease(m, e) : mesh_edge_bweight(m, e);
        n++;
    }
    return n ? sum / (float)n : 0.0f;
}

static void reverse_face(Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    // keep the first corner, reverse the rest (Blender's BM_face_normal_flip keeps l_first)
    for (uint32_t i = 1; i < (n + 1) / 2; i++) {
        uint32_t a = s + i, b = s + n - i;
        uint32_t tv = m->loops[a];
        m->loops[a] = m->loops[b];
        m->loops[b] = tv;
        if (m->uv) {
            float tu[2] = { m->uv[a][0], m->uv[a][1] };
            m->uv[a][0] = m->uv[b][0];
            m->uv[a][1] = m->uv[b][1];
            m->uv[b][0] = tu[0];
            m->uv[b][1] = tu[1];
        }
        if (m->lflag) {
            uint8_t tf = m->lflag[a];
            m->lflag[a] = m->lflag[b];
            m->lflag[b] = tf;
        }
    }
}

uint32_t mesh_flip_normals(Mesh* m) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (mesh_face_selected(m, f)) {
            reverse_face(m, f);
            n++;
        }
    if (n) {
        mesh_rebuild(m);
        m->uv_revision++;
    }
    return n;
}

uint32_t mesh_normals_make_consistent(Mesh* m, bool inside) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint8_t* flip = calloc(m->face_count + 1, 1);
    uint8_t* seen = calloc(m->face_count + 1, 1);
    uint32_t* queue = malloc(sizeof *queue * (m->face_count + 1));
    uint32_t* comp = malloc(sizeof *comp * (m->face_count + 1));
    uint32_t flipped = 0;
    if (fsel && flip && seen && queue && comp) {
        for (uint32_t f0 = 0; f0 < m->face_count; f0++) {
            if (!fsel[f0] || seen[f0]) continue;
            // BFS keeping each neighbor wound against the shared edge
            uint32_t qh = 0, qt = 0, nc = 0;
            queue[qt++] = f0;
            seen[f0] = 1;
            while (qh < qt) {
                uint32_t f = queue[qh++];
                comp[nc++] = f;
                for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
                    uint32_t e = t.le[l];
                    if (mt_ecount(&t, e) != 2) continue;
                    uint32_t l2 = mt_lradial(&t, l);
                    uint32_t g = t.lf[l2];
                    if (!fsel[g] || seen[g]) continue;
                    // same direction on the edge (accounting for flips so far) means g must flip
                    bool same = mt_lv(&t, l) == mt_lv(&t, l2);
                    flip[g] = (uint8_t)(same ? !flip[f] : flip[f]);
                    seen[g] = 1;
                    queue[qt++] = g;
                }
            }
            // outwards: the signed volume of the component (as wound after the flips) must be positive
            double vol = 0.0;
            for (uint32_t i = 0; i < nc; i++) {
                uint32_t f = comp[i], s = m->face_start[f], n = m->face_size[f];
                for (uint32_t k = 1; k + 1 < n; k++) {
                    vec3 a = m->co[m->loops[s]], b = m->co[m->loops[s + k]], c = m->co[m->loops[s + k + 1]];
                    double v6 = (double)v3_dot(a, v3_cross(b, c));
                    vol += flip[f] ? -v6 : v6;
                }
            }
            bool out_ok = inside ? vol <= 0.0 : vol >= 0.0;
            if (!out_ok)
                for (uint32_t i = 0; i < nc; i++) flip[comp[i]] = (uint8_t)!flip[comp[i]];
        }
        for (uint32_t f = 0; f < m->face_count; f++)
            if (flip[f]) {
                reverse_face(m, f);
                flipped++;
            }
    }
    free(fsel);
    free(flip);
    free(seen);
    free(queue);
    free(comp);
    mesh_topo_free(&t);
    if (flipped) {
        mesh_rebuild(m);
        m->uv_revision++;
    }
    return flipped;
}

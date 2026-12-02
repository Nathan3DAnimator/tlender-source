// Selection tools (mesh_ops.h): Select Similar, Select Sharp Edges, Linked Flat Faces, Checker Deselect, Grow / Shrink
// and Select Linked, as Blender's. The selection lives on the vertices: an edge or face is selected when all its
// vertices are, so face and edge results are written through their vertices.
#include "mesh_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh_ops_util.h"
#include "mesh_topo.h"

static float face_area(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    vec3 a = v3(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) a = v3_add(a, v3_cross(m->co[m->loops[s + i]], m->co[m->loops[s + (i + 1) % n]]));
    return 0.5f * v3_len(a);
}

static float face_perimeter(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    float p = 0.0f;
    for (uint32_t i = 0; i < n; i++) p += mo_dist(m->co[m->loops[s + i]], m->co[m->loops[s + (i + 1) % n]]);
    return p;
}

uint32_t mesh_select_similar(Mesh* m, SelectMode mode, int type, float thr) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint32_t added = 0;
    if (mode == SELECT_FACE) {
        uint8_t* fsel = mesh_selected_faces_mask(m);
        uint32_t* sel = malloc(sizeof *sel * (m->face_count + 1));
        uint32_t ns = 0;
        for (uint32_t f = 0; fsel && sel && f < m->face_count; f++)
            if (fsel[f]) sel[ns++] = f;
        for (uint32_t f = 0; fsel && sel && ns && f < m->face_count; f++) {
            if (fsel[f]) continue;
            bool match = false;
            vec3 nf = mesh_face_normal(m, f);
            for (uint32_t i = 0; i < ns && !match; i++) {
                uint32_t g = sel[i];
                switch (type) {
                case SIMILAR_NORMAL: match = mo_angle(nf, mesh_face_normal(m, g)) <= thr * TL_PI; break;
                case SIMILAR_AREA: match = fabsf(face_area(m, f) - face_area(m, g)) <= thr; break;
                case SIMILAR_PERIMETER: match = fabsf(face_perimeter(m, f) - face_perimeter(m, g)) <= thr; break;
                case SIMILAR_COPLANAR: {
                    vec3 ng = mesh_face_normal(m, g);
                    float dist = fabsf(v3_dot(v3_sub(mesh_face_center(m, f), mesh_face_center(m, g)), ng));
                    match = mo_angle(nf, ng) <= thr * TL_PI && dist <= thr;
                    break;
                }
                case SIMILAR_SIDES: match = m->face_size[f] == m->face_size[g]; break;
                case SIMILAR_MATERIAL: match = (m->face_mat ? m->face_mat[f] : 0) == (m->face_mat ? m->face_mat[g] : 0); break;
                case SIMILAR_SMOOTH: match = mesh_face_smooth(m, f) == mesh_face_smooth(m, g); break;
                default: break;
                }
            }
            if (match) {
                mesh_select_face(m, f, true);
                added++;
            }
        }
        free(fsel);
        free(sel);
    } else if (mode == SELECT_EDGE) {
        uint8_t* esel = mesh_selected_edges_mask(m);
        uint32_t* sel = malloc(sizeof *sel * (m->edge_count + 1));
        uint32_t ns = 0;
        for (uint32_t e = 0; esel && sel && e < m->edge_count; e++)
            if (esel[e]) sel[ns++] = e;
        for (uint32_t e = 0; esel && sel && ns && e < m->edge_count; e++) {
            if (esel[e]) continue;
            vec3 de = v3_sub(m->co[m->edges[e][1]], m->co[m->edges[e][0]]);
            float le = v3_len(de);
            bool match = false;
            for (uint32_t i = 0; i < ns && !match; i++) {
                uint32_t g = sel[i];
                vec3 dg = v3_sub(m->co[m->edges[g][1]], m->co[m->edges[g][0]]);
                switch (type) {
                case SIMILAR_LENGTH: match = fabsf(le - v3_len(dg)) <= thr; break;
                case SIMILAR_DIRECTION: {
                    float a = mo_angle(de, dg);
                    if (a > TL_PI / 2.0f) a = TL_PI - a;
                    match = a <= thr * TL_PI / 2.0f;
                    break;
                }
                case SIMILAR_FACES: match = mt_ecount(&t, e) == mt_ecount(&t, g); break;
                case SIMILAR_SEAM: match = mesh_edge_seam(m, e) == mesh_edge_seam(m, g); break;
                case SIMILAR_SHARP: match = mesh_edge_sharp(m, e) == mesh_edge_sharp(m, g); break;
                case SIMILAR_CREASE: match = fabsf(mesh_edge_crease(m, e) - mesh_edge_crease(m, g)) <= thr; break;
                case SIMILAR_BWEIGHT: match = fabsf(mesh_edge_bweight(m, e) - mesh_edge_bweight(m, g)) <= thr; break;
                default: break;
                }
            }
            if (match) {
                m->vsel[m->edges[e][0]] = m->vsel[m->edges[e][1]] = true;
                added++;
            }
        }
        free(esel);
        free(sel);
    } else {
        vec3* vno = malloc(sizeof *vno * (m->vert_count + 1));
        bool* was = malloc(sizeof *was * (m->vert_count + 1));
        if (vno && was) {
            mesh_vertex_normals(m, vno);
            memcpy(was, m->vsel, sizeof *was * m->vert_count);
            for (uint32_t v = 0; v < m->vert_count; v++) {
                if (was[v]) continue;
                bool match = false;
                for (uint32_t g = 0; g < m->vert_count && !match; g++) {
                    if (!was[g]) continue;
                    switch (type) {
                    case SIMILAR_VERT_NORMAL: match = mo_angle(vno[v], vno[g]) <= thr * TL_PI; break;
                    case SIMILAR_VERT_EDGES: match = mt_vdegree(&t, v) == mt_vdegree(&t, g); break;
                    case SIMILAR_VERT_FACES: match = t.vstart[v + 1] - t.vstart[v] == t.vstart[g + 1] - t.vstart[g]; break;
                    default: break;
                    }
                }
                if (match) {
                    m->vsel[v] = true;
                    added++;
                }
            }
        }
        free(vno);
        free(was);
    }
    mesh_topo_free(&t);
    if (added) m->overlay_dirty = true;
    return added;
}

uint32_t mesh_select_sharp_edges(Mesh* m, float sharpness) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (mt_ecount(&t, e) != 2) continue;
        float a = mo_angle(mesh_face_normal(m, t.lf[mt_eloop(&t, e, 0)]), mesh_face_normal(m, t.lf[mt_eloop(&t, e, 1)]));
        if (a > sharpness) {
            n++;
            m->vsel[m->edges[e][0]] = m->vsel[m->edges[e][1]] = true;
        }
    }
    mesh_topo_free(&t);
    if (n) m->overlay_dirty = true;
    return n;
}

uint32_t mesh_select_linked_flat(Mesh* m, float sharpness) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    uint8_t* fsel = mesh_selected_faces_mask(m);
    uint32_t* queue = malloc(sizeof *queue * (m->face_count + 1));
    uint32_t added = 0;
    if (fsel && queue) {
        uint32_t qh = 0, qt = 0;
        for (uint32_t f = 0; f < m->face_count; f++)
            if (fsel[f]) queue[qt++] = f;
        while (qh < qt) {
            uint32_t f = queue[qh++];
            vec3 nf = mesh_face_normal(m, f);
            for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
                uint32_t l2 = mt_lradial(&t, l);
                if (l2 == MT_NONE) continue;
                uint32_t g = t.lf[l2];
                if (fsel[g]) continue;
                if (mo_angle(nf, mesh_face_normal(m, g)) <= sharpness) {
                    fsel[g] = 1;
                    queue[qt++] = g;
                    added++;
                }
            }
        }
        for (uint32_t f = 0; f < m->face_count; f++)
            if (fsel[f]) mesh_select_face(m, f, true);
    }
    free(fsel);
    free(queue);
    mesh_topo_free(&t);
    return added;
}

uint32_t mesh_select_checker(Mesh* m, SelectMode mode, int skip, int nth, int offset) {
    (void)mode; // the selection lives on vertices: the checker walks them (faces share their corners)
    if (nth < 1) nth = 1;
    if (skip < 1) skip = 1;
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    int32_t* depth = malloc(sizeof *depth * (m->vert_count + 1));
    uint32_t* queue = malloc(sizeof *queue * (m->vert_count + 1));
    uint32_t removed = 0;
    if (depth && queue) {
        for (uint32_t v = 0; v < m->vert_count; v++) depth[v] = -1;
        for (uint32_t v0 = 0; v0 < m->vert_count; v0++) {
            if (!m->vsel[v0] || depth[v0] >= 0) continue;
            uint32_t qh = 0, qt = 0;
            queue[qt++] = v0;
            depth[v0] = 0;
            while (qh < qt) {
                uint32_t v = queue[qh++];
                for (uint32_t i = t.vestart[v]; i < t.vestart[v + 1]; i++) {
                    uint32_t w = mt_eother(&t, t.vedges[i], v);
                    if (!m->vsel[w] || depth[w] >= 0) continue;
                    depth[w] = depth[v] + 1;
                    queue[qt++] = w;
                }
            }
        }
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (depth[v] >= 0 && ((depth[v] + offset) % (skip + nth) + skip + nth) % (skip + nth) >= skip) {
                m->vsel[v] = false;
                removed++;
            }
    }
    free(depth);
    free(queue);
    mesh_topo_free(&t);
    if (removed) m->overlay_dirty = true;
    return removed;
}

uint32_t mesh_select_grow(Mesh* m, bool face_step) {
    bool* nsel = malloc(sizeof *nsel * (m->vert_count + 1));
    if (!nsel) return 0;
    memcpy(nsel, m->vsel, sizeof *nsel * m->vert_count);
    uint32_t added = 0;
    if (face_step) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            bool any = false;
            for (uint32_t i = 0; i < n && !any; i++) any = m->vsel[m->loops[s + i]];
            if (any)
                for (uint32_t i = 0; i < n; i++) nsel[m->loops[s + i]] = true;
        }
    }
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        if (m->vsel[a]) nsel[b] = true;
        if (m->vsel[b]) nsel[a] = true;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) {
        added += nsel[v] && !m->vsel[v];
        m->vsel[v] = nsel[v];
    }
    free(nsel);
    if (added) m->overlay_dirty = true;
    return added;
}

uint32_t mesh_select_shrink(Mesh* m, bool face_step) {
    bool* nsel = malloc(sizeof *nsel * (m->vert_count + 1));
    if (!nsel) return 0;
    memcpy(nsel, m->vsel, sizeof *nsel * m->vert_count);
    if (face_step) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            bool all = true;
            for (uint32_t i = 0; i < n && all; i++) all = m->vsel[m->loops[s + i]];
            if (!all)
                for (uint32_t i = 0; i < n; i++) nsel[m->loops[s + i]] = false;
        }
    } else {
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t a = m->edges[e][0], b = m->edges[e][1];
            if (!m->vsel[a]) nsel[b] = false;
            if (!m->vsel[b]) nsel[a] = false;
        }
    }
    uint32_t removed = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        removed += m->vsel[v] && !nsel[v];
        m->vsel[v] = nsel[v];
    }
    free(nsel);
    if (removed) m->overlay_dirty = true;
    return removed;
}

uint32_t mesh_ops_select_linked(Mesh* m, int64_t pick, bool deselect) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return 0;
    // faces flood across edges that are not seams (Blender's default delimit), from the faces of the start vertices
    uint8_t* reached = calloc(m->face_count + 1, 1);
    uint8_t* vreach = calloc(m->vert_count + 1, 1);
    uint32_t* queue = malloc(sizeof *queue * (m->face_count + 1));
    uint32_t* vq = malloc(sizeof *vq * (m->vert_count + 1));
    uint32_t changed = 0;
    if (reached && vreach && queue && vq) {
        uint32_t qh = 0, qt = 0, vh = 0, vt = 0;
        for (uint32_t v = 0; v < m->vert_count; v++) {
            bool start = pick >= 0 ? (uint64_t)pick == v : m->vsel[v];
            if (!start) continue;
            vreach[v] = 1;
            vq[vt++] = v;
            for (uint32_t i = t.vstart[v]; i < t.vstart[v + 1]; i++) {
                uint32_t f = t.lf[t.vloops[i]];
                if (!reached[f]) {
                    reached[f] = 1;
                    queue[qt++] = f;
                }
            }
        }
        while (qh < qt) {
            uint32_t f = queue[qh++];
            for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) {
                vreach[m->loops[l]] = 1;
                if (mesh_edge_seam(m, t.le[l])) continue;
                uint32_t l2 = mt_lradial(&t, l);
                if (l2 == MT_NONE) continue;
                uint32_t g = t.lf[l2];
                if (!reached[g]) {
                    reached[g] = 1;
                    queue[qt++] = g;
                }
            }
        }
        // loose edges and wire vertices: by edges
        while (vh < vt) {
            uint32_t v = vq[vh++];
            for (uint32_t e = 0; e < m->loose_count; e++) {
                uint32_t a = m->loose[e][0], b = m->loose[e][1];
                uint32_t w = a == v ? b : (b == v ? a : MT_NONE);
                if (w != MT_NONE && !vreach[w]) {
                    vreach[w] = 1;
                    vq[vt++] = w;
                }
            }
        }
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (vreach[v] && m->vsel[v] == deselect) {
                m->vsel[v] = !deselect;
                changed++;
            }
    }
    free(reached);
    free(vreach);
    free(queue);
    free(vq);
    mesh_topo_free(&t);
    if (changed) m->overlay_dirty = true;
    return changed;
}

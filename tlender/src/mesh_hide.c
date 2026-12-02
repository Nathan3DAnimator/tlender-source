#include "mesh_hide.h"

#include <stdlib.h>
#include <string.h>

#include "mesh_attr.h"
#include "platform.h"
#include "sculpt.h"

const float* mesh_hidden_verts(const Mesh* m) {
    const MeshAttr* a = mesh_attr_find(m, MESH_HIDE_VERT_ATTR);
    if (!a || a->domain != MESH_ATTR_POINT || a->comps != 1 || a->count != m->vert_count) return NULL;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (a->data[v] != 0.0f) return a->data;
    return NULL;
}

const uint8_t* mesh_hidden_faces(const Mesh* m) {
    const uint8_t* h = sculpt_hide(m);
    for (uint32_t f = 0; h && f < m->face_count; f++)
        if (h[f]) return h;
    return NULL;
}

bool mesh_hide_any(const Mesh* m) { return mesh_hidden_verts(m) || mesh_hidden_faces(m); }

bool mesh_vert_hidden(const Mesh* m, uint32_t v) {
    const MeshAttr* a = mesh_attr_find(m, MESH_HIDE_VERT_ATTR);
    return a && a->domain == MESH_ATTR_POINT && a->comps == 1 && a->count == m->vert_count && v < a->count && a->data[v] != 0.0f;
}

bool mesh_face_hidden(const Mesh* m, uint32_t f) {
    const uint8_t* h = sculpt_hide(m);
    if (h && f < m->face_count && h[f]) return true;
    const float* vh = NULL;
    const MeshAttr* a = mesh_attr_find(m, MESH_HIDE_VERT_ATTR);
    if (a && a->domain == MESH_ATTR_POINT && a->comps == 1 && a->count == m->vert_count) vh = a->data;
    if (!vh || f >= m->face_count) return false;
    for (uint32_t i = 0; i < m->face_size[f]; i++)
        if (vh[m->loops[m->face_start[f] + i]] != 0.0f) return true;
    return false;
}

// Whether face f has the edge a-b (two consecutive corners)
static bool face_has_edge(const Mesh* m, uint32_t f, uint32_t a, uint32_t b) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++) {
        uint32_t u = m->loops[s + i], w = m->loops[s + (i + 1 < n ? i + 1 : 0)];
        if ((u == a && w == b) || (u == b && w == a)) return true;
    }
    return false;
}

typedef struct EdgeHideJob {
    const Mesh* m;
    const MeshAdjacency* adj;
    const float* vh;
    const uint8_t* fh;
    uint8_t* out;
} EdgeHideJob;

#define HIDE_CHUNK 65536

// An edge hides with a hidden vertex, or when every face on it is hidden (the faces around its first vertex, from the
// cached adjacency: no edge map to build)
static void edge_hide_chunk(void* arg, int c) {
    EdgeHideJob* j = arg;
    const Mesh* m = j->m;
    uint32_t a0 = (uint32_t)c * HIDE_CHUNK, a1 = a0 + HIDE_CHUNK < m->edge_count ? a0 + HIDE_CHUNK : m->edge_count;
    for (uint32_t e = a0; e < a1; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        bool h = j->vh && (j->vh[a] != 0.0f || j->vh[b] != 0.0f);
        if (!h && j->fh) {
            bool any = false, shown = false;
            for (uint32_t k = j->adj->start[a]; k < j->adj->start[a + 1] && !shown; k++) {
                uint32_t f = j->adj->face[k];
                if (!face_has_edge(m, f, a, b)) continue;
                any = true;
                shown = !j->fh[f];
            }
            h = any && !shown;
        }
        j->out[e] = h;
    }
}

uint8_t* mesh_hidden_edges(const Mesh* m) {
    const float* vh = mesh_hidden_verts(m);
    const uint8_t* fh = mesh_hidden_faces(m);
    if (!vh && !fh) return NULL;
    uint8_t* out = calloc(m->edge_count + 1, 1);
    const MeshAdjacency* adj = fh ? mesh_adjacency((Mesh*)m) : NULL; // a runtime cache of the mesh
    if (!out || (fh && !adj)) {
        free(out);
        return NULL;
    }
    EdgeHideJob j = { m, adj, vh, fh, out };
    int chunks = (int)((m->edge_count + HIDE_CHUNK - 1) / HIDE_CHUNK);
    if (chunks > 1) tl_parallel_for(chunks, edge_hide_chunk, &j);
    else if (chunks) edge_hide_chunk(&j, 0);
    return out;
}

static float* vert_hide_ensure(Mesh* m) {
    const MeshAttr* a = mesh_attr_find(m, MESH_HIDE_VERT_ATTR);
    bool had = a && a->domain == MESH_ATTR_POINT && a->comps == 1 && a->count == m->vert_count;
    if (had) return a->data;
    return mesh_attr_ensure(m, MESH_HIDE_VERT_ATTR, MESH_ATTR_POINT, 1, false); // cleared
}

void mesh_hide_deselect(Mesh* m) {
    const float* vh = mesh_hidden_verts(m);
    if (!vh) return;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (vh[v] != 0.0f && m->vsel[v]) {
            m->vsel[v] = false;
            m->overlay_dirty = true;
        }
}

uint32_t mesh_hide(Mesh* m, SelectMode mode, bool unselected) {
    if (!m->vert_count) return 0;
    float* vh = vert_hide_ensure(m);
    uint8_t* fh = m->face_count ? sculpt_hide_ensure(m) : NULL;
    if (!vh || (m->face_count && !fh)) return 0;
    uint32_t n = 0;
    if (mode == SELECT_VERTEX) {
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (vh[v] == 0.0f && m->vsel[v] != unselected) {
                vh[v] = 1.0f;
                n++;
            }
        for (uint32_t f = 0; f < m->face_count; f++) // the faces on a hidden vertex
            for (uint32_t i = 0; i < m->face_size[f] && !fh[f]; i++)
                if (vh[m->loops[m->face_start[f] + i]] != 0.0f) fh[f] = 1, n++;
    } else {
        // face mode: the selected faces; edge mode: the faces on a selected edge (two consecutive selected corners)
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (fh[f]) continue;
            bool hide = false;
            if (mode == SELECT_FACE) {
                hide = mesh_face_selected(m, f) != unselected;
            } else {
                uint32_t s = m->face_start[f], fn = m->face_size[f];
                for (uint32_t i = 0; i < fn && !hide; i++) {
                    uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1 < fn ? i + 1 : 0)];
                    bool shown = vh[a] == 0.0f && vh[b] == 0.0f, sel = m->vsel[a] && m->vsel[b];
                    hide = shown && sel != unselected;
                }
            }
            if (hide) fh[f] = 1, n++;
        }
        // the vertices left on hidden faces only (loose edges keep theirs)
        uint8_t* use = calloc(m->vert_count + 1, 1); // bit 0: on a face, bit 1: on a visible face or a loose edge
        if (use) {
            for (uint32_t f = 0; f < m->face_count; f++)
                for (uint32_t i = 0; i < m->face_size[f]; i++) use[m->loops[m->face_start[f] + i]] |= fh[f] ? 1 : 3;
            for (uint32_t e = 0; e < m->loose_count; e++) use[m->loose[e][0]] |= 2, use[m->loose[e][1]] |= 2;
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (vh[v] == 0.0f && use[v] == 1) vh[v] = 1.0f, n++;
            free(use);
        }
    }
    mesh_attr_changed(m, MESH_HIDE_VERT_ATTR);
    // hidden elements are never selected. In edge and face mode the selection lives on the edges and faces (Blender
    // flushes it down from them): the vertices of hidden faces drop out of it too, else they would still move with G.
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (vh[v] != 0.0f) m->vsel[v] = false;
    if (fh && mode != SELECT_VERTEX)
        for (uint32_t f = 0; f < m->face_count; f++)
            if (fh[f])
                for (uint32_t i = 0; i < m->face_size[f]; i++) m->vsel[m->loops[m->face_start[f] + i]] = false;
    m->overlay_dirty = true; // the edit overlay and the surface of Edit Mode follow (renderer.c)
    return n;
}

uint32_t mesh_reveal(Mesh* m, bool select) {
    uint32_t n = 0;
    const MeshAttr* a = mesh_attr_find(m, MESH_HIDE_VERT_ATTR);
    if (a && a->domain == MESH_ATTR_POINT && a->comps == 1 && a->count == m->vert_count) {
        float* vh = a->data;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (vh[v] != 0.0f) {
                if (select) m->vsel[v] = true;
                n++;
            }
        mesh_attr_remove(m, MESH_HIDE_VERT_ATTR);
    }
    uint8_t* fh = sculpt_hide(m);
    for (uint32_t f = 0; fh && f < m->face_count; f++) {
        if (!fh[f]) continue;
        fh[f] = 0;
        n++;
        if (select)
            for (uint32_t i = 0; i < m->face_size[f]; i++) m->vsel[m->loops[m->face_start[f] + i]] = true;
    }
    if (n) m->overlay_dirty = true;
    return n;
}

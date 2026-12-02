// The mesh core of the MCP tools (mcp_mesh.h): validation of a mesh sent by an AI, building it with one rebuild, the
// integrity check, topology stamps, the selection by indices and the argument parsers of the mesh tools. Main thread.
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_mesh.h"
#include "mcp_tool_util.h"
#include "scene.h"
#include "sculpt.h"

// --- Validation -------------------------------------------------------------------------------------------------------

static bool refuse(McpMeshReport* r, McpMeshProblem p, uint32_t where, uint32_t corner, const char* fmt, ...) {
    r->problem = p;
    r->where = where;
    r->corner = corner;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(r->message, sizeof r->message, fmt, ap);
    va_end(ap);
    return false;
}

static bool good_number(float v) { return isfinite(v) && fabsf(v) <= MCP_MESH_MAX_COORD; }

typedef struct KeyFace {
    uint64_t key;
    uint32_t face;
    uint32_t forward; // the face walks the edge from its smaller vertex
} KeyFace;

static int cmp_key_face(const void* a, const void* b) {
    const KeyFace *x = a, *y = b;
    if (x->key != y->key) return x->key < y->key ? -1 : 1;
    return x->face < y->face ? -1 : x->face > y->face;
}

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

static uint64_t edge_key(uint32_t a, uint32_t b) { return a < b ? (uint64_t)a << 32 | b : (uint64_t)b << 32 | a; }

// Two faces on the same set of vertices: each face's vertices sorted, then the faces sorted by the hash of that set.
static bool check_duplicate_faces(const McpMeshInput* in, const uint32_t* start, McpMeshReport* r) {
    uint32_t* sorted = malloc(sizeof *sorted * (in->loop_count ? in->loop_count : 1));
    KeyFace* k = malloc(sizeof *k * (in->face_count ? in->face_count : 1));
    if (!sorted || !k) {
        free(sorted);
        free(k);
        return refuse(r, MCP_MESH_NO_MEMORY, 0, 0, "out of memory checking the faces: send a smaller mesh");
    }
    if (in->loop_count) memcpy(sorted, in->loops, sizeof *sorted * in->loop_count);
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t n = in->face_size[f];
        qsort(sorted + start[f], n, sizeof *sorted, cmp_u32);
        uint64_t h = 1469598103934665603ull ^ n;
        for (uint32_t i = 0; i < n; i++) h = (h ^ sorted[start[f] + i]) * 1099511628211ull;
        k[f] = (KeyFace){ h, f, 0 };
    }
    qsort(k, in->face_count, sizeof *k, cmp_key_face);
    uint32_t bad = UINT32_MAX, first = 0;
    for (uint32_t i = 0; i < in->face_count; i++)
        for (uint32_t j = i + 1; j < in->face_count && k[j].key == k[i].key; j++) {
            uint32_t a = k[i].face, b = k[j].face;
            if (in->face_size[a] != in->face_size[b] ||
                memcmp(sorted + start[a], sorted + start[b], sizeof *sorted * in->face_size[a]) != 0)
                continue;
            if (b < bad) bad = b, first = a;
            break;
        }
    free(sorted);
    free(k);
    if (bad == UINT32_MAX) return true;
    r->other = first;
    return refuse(r, MCP_MESH_DUPLICATE_FACE, bad, 0, "faces[%u] uses the same vertices as faces[%u]: remove one of the two", bad, first);
}

static double face_area(const McpMeshInput* in, uint32_t s, uint32_t n) {
    double x = 0, y = 0, z = 0;
    for (uint32_t i = 0; i < n; i++) { // Newell
        const float* a = in->co + 3 * (size_t)in->loops[s + i];
        const float* b = in->co + 3 * (size_t)in->loops[s + (i + 1) % n];
        x += ((double)a[1] - b[1]) * ((double)a[2] + b[2]);
        y += ((double)a[2] - b[2]) * ((double)a[0] + b[0]);
        z += ((double)a[0] - b[0]) * ((double)a[1] + b[1]);
    }
    return 0.5 * sqrt(x * x + y * y + z * z);
}

static bool warnings(const McpMeshInput* in, const uint32_t* start, McpMeshReport* r) {
    KeyFace* k = malloc(sizeof *k * (in->loop_count ? in->loop_count : 1));
    uint8_t* used = calloc(in->vert_count ? in->vert_count : 1, 1);
    if (!k || !used) {
        free(k);
        free(used);
        return refuse(r, MCP_MESH_NO_MEMORY, 0, 0, "out of memory checking the edges: send a smaller mesh");
    }
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = start[f], n = in->face_size[f];
        if (face_area(in, s, n) < 1e-12) {
            if (r->degenerate_faces < MCP_WARN_LIST_MAX) r->first_degenerate[r->degenerate_faces] = f;
            r->degenerate_faces++;
        }
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = in->loops[s + i], b = in->loops[s + (i + 1) % n];
            used[a] = 1;
            k[s + i] = (KeyFace){ edge_key(a, b), f, a < b };
        }
    }
    qsort(k, in->loop_count, sizeof *k, cmp_key_face);
    for (uint32_t i = 0, j; i < in->loop_count; i = j) {
        for (j = i + 1; j < in->loop_count && k[j].key == k[i].key; j++) {}
        if (j - i > 2) r->nonmanifold_edges++;
        else if (j - i == 2 && k[i].forward == k[i + 1].forward) {
            if (r->flipped_edges < MCP_WARN_LIST_MAX) r->first_flipped_face[r->flipped_edges] = k[i + 1].face;
            r->flipped_edges++;
        }
    }
    for (uint32_t e = 0; e < in->edge_count; e++) used[in->edges[2 * e]] = used[in->edges[2 * e + 1]] = 1;
    for (uint32_t v = 0; v < in->vert_count; v++) r->loose_verts += !used[v];
    free(k);
    free(used);
    return true;
}

bool mcp_mesh_validate(const McpMeshInput* in, McpMeshReport* r) {
    memset(r, 0, sizeof *r);
    if (in->vert_count > MCP_MESH_MAX_VERTS || in->face_count > MCP_MESH_MAX_FACES || in->loop_count > MCP_MESH_MAX_LOOPS ||
        in->edge_count > MCP_MESH_MAX_EDGES_IN)
        return refuse(r, MCP_MESH_TOO_BIG, 0, 0,
                      "the mesh is too big (%u vertices, %u faces, %u corners, %u edges; at most %u, %u, %u, %u): split it into several objects",
                      in->vert_count, in->face_count, in->loop_count, in->edge_count, MCP_MESH_MAX_VERTS, MCP_MESH_MAX_FACES,
                      MCP_MESH_MAX_LOOPS, MCP_MESH_MAX_EDGES_IN);
    for (size_t i = 0; i < 3 * (size_t)in->vert_count; i++)
        if (!good_number(in->co[i]))
            return refuse(r, MCP_MESH_NOT_FINITE, (uint32_t)(i / 3), 0,
                          "vertex %u has a coordinate that is not finite or is over %g m: send finite numbers within that range",
                          (uint32_t)(i / 3), (double)MCP_MESH_MAX_COORD);
    uint32_t* start = malloc(sizeof *start * (in->face_count ? in->face_count : 1));
    uint32_t* mark = calloc(in->vert_count ? in->vert_count : 1, sizeof *mark);
    if (!start || !mark) {
        free(start);
        free(mark);
        return refuse(r, MCP_MESH_NO_MEMORY, 0, 0, "out of memory checking the mesh: send a smaller one");
    }
    uint64_t at = 0;
    bool ok = true;
    for (uint32_t f = 0; ok && f < in->face_count; f++) {
        uint32_t n = in->face_size[f];
        if (n < 3) ok = refuse(r, MCP_MESH_FACE_TOO_SMALL, f, 0, "faces[%u] has %u corners: a face needs at least 3 (loose edges go in \"edges\")", f, n);
        else if (n > MCP_MESH_MAX_FACE_SIZE)
            ok = refuse(r, MCP_MESH_FACE_TOO_BIG, f, 0, "faces[%u] has %u corners: at most %u, split it into smaller faces", f, n, MCP_MESH_MAX_FACE_SIZE);
        else if (at + n > in->loop_count)
            ok = refuse(r, MCP_MESH_LOOP_COUNT, f, 0, "the face sizes add up to more than the %u corners given: sizes and idx must match", in->loop_count);
        if (!ok) break;
        start[f] = (uint32_t)at;
        for (uint32_t i = 0; ok && i < n; i++) {
            uint32_t v = in->loops[at + i];
            if (v >= in->vert_count)
                ok = refuse(r, MCP_MESH_BAD_INDEX, f, i, "faces[%u][%u] is vertex %u, the mesh has %u vertices (0..%u): fix the index or add the vertex",
                            f, i, v, in->vert_count, in->vert_count ? in->vert_count - 1 : 0);
            else if (mark[v] == f + 1)
                ok = refuse(r, MCP_MESH_REPEATED_VERTEX, f, i, "faces[%u][%u] repeats vertex %u: each vertex once per face", f, i, v);
            else mark[v] = f + 1;
        }
        at += n;
    }
    if (ok && at != in->loop_count)
        ok = refuse(r, MCP_MESH_LOOP_COUNT, 0, 0, "the face sizes add up to %u but %u corners were given: sizes and idx must match", (uint32_t)at,
                    in->loop_count);
    for (size_t i = 0; ok && in->uv && i < 2 * (size_t)in->loop_count; i++)
        if (!good_number(in->uv[i]))
            ok = refuse(r, MCP_MESH_NOT_FINITE, (uint32_t)(i / 2), 0, "the UV of corner %u is not finite or is over %g: send finite numbers",
                        (uint32_t)(i / 2), (double)MCP_MESH_MAX_COORD);
    for (uint32_t e = 0; ok && e < in->edge_count; e++) {
        uint32_t a = in->edges[2 * (size_t)e], b = in->edges[2 * (size_t)e + 1];
        if (a >= in->vert_count || b >= in->vert_count)
            ok = refuse(r, MCP_MESH_BAD_INDEX, e, 0, "edges[%u] joins vertex %u and %u, the mesh has %u vertices (0..%u): fix the index", e, a, b,
                        in->vert_count, in->vert_count ? in->vert_count - 1 : 0);
        else if (a == b) ok = refuse(r, MCP_MESH_BAD_EDGE, e, 0, "edges[%u] has both ends on vertex %u: remove it or give two vertices", e, a);
    }
    for (uint32_t f = 0; ok && in->face_mat && f < in->face_count; f++)
        if (in->face_mat[f] >= TL_MAX_SLOTS)
            ok = refuse(r, MCP_MESH_BAD_SLOT, f, 0, "faces[%u] uses material slot %u: slots go from 0 to %d", f, in->face_mat[f], TL_MAX_SLOTS - 1);
    if (ok) ok = check_duplicate_faces(in, start, r);
    if (ok) ok = warnings(in, start, r);
    free(start);
    free(mark);
    return ok;
}

// --- Build --------------------------------------------------------------------------------------------------------------

static int cmp_u64(const void* a, const void* b) {
    uint64_t x = *(const uint64_t*)a, y = *(const uint64_t*)b;
    return x < y ? -1 : x > y;
}

// The loose edges asked, without the pairs that are a face's edge and without repeats (the edges don't exist yet:
// mesh_add_loose_pairs needs them, which would take a second rebuild).
static bool add_loose(Mesh* m, const McpMeshInput* in) {
    if (!in->edge_count) return true;
    uint64_t* have = malloc(sizeof *have * (in->loop_count ? in->loop_count : 1));
    uint64_t* want = malloc(sizeof *want * in->edge_count);
    if (!have || !want) {
        free(have);
        free(want);
        return false;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) have[s + i] = edge_key(m->loops[s + i], m->loops[s + (i + 1) % n]);
    }
    qsort(have, m->loop_count, sizeof *have, cmp_u64);
    for (uint32_t e = 0; e < in->edge_count; e++) want[e] = edge_key(in->edges[2 * (size_t)e], in->edges[2 * (size_t)e + 1]);
    qsort(want, in->edge_count, sizeof *want, cmp_u64);
    for (uint32_t e = 0; e < in->edge_count; e++) {
        if (e && want[e] == want[e - 1]) continue;
        if (m->loop_count && bsearch(&want[e], have, m->loop_count, sizeof *have, cmp_u64)) continue;
        mesh_add_loose_edge(m, (uint32_t)(want[e] >> 32), (uint32_t)want[e]);
    }
    free(have);
    free(want);
    return true;
}

bool mcp_mesh_build(Mesh* m, const McpMeshInput* in) {
    for (uint32_t v = 0; v < in->vert_count; v++) mesh_add_vert(m, v3(in->co[3 * (size_t)v], in->co[3 * (size_t)v + 1], in->co[3 * (size_t)v + 2]));
    uint32_t at = 0;
    for (uint32_t f = 0; f < in->face_count; f++) {
        mesh_add_face_uv(m, in->loops + at, in->uv ? (const float (*)[2])(const void*)(in->uv + 2 * (size_t)at) : NULL, in->face_size[f]);
        if (in->smooth && in->smooth[f]) m->fflag[f] |= MESH_FACE_SMOOTH;
        if (in->face_mat) m->face_mat[f] = in->face_mat[f];
        at += in->face_size[f];
    }
    if (!add_loose(m, in)) {
        mesh_free(m);
        mesh_reset(m);
        return false;
    }
    m->no_uv = !in->uv;
    mesh_rebuild(m);
    if (in->smooth) mesh_shading_changed(m);
    if (in->uv) mesh_uv_changed(m);
    return true;
}

// --- Integrity ------------------------------------------------------------------------------------------------------------

static bool broken(char* why, size_t cap, const char* fmt, ...) {
    if (why && cap) {
        va_list ap;
        va_start(ap, fmt);
        vsnprintf(why, cap, fmt, ap);
        va_end(ap);
    }
    return false;
}

bool mcp_mesh_check(const Mesh* m, char* why, size_t cap) {
    if (why && cap) why[0] = '\0';
    if (m->vert_count > m->vert_cap || m->loop_count > m->loop_cap || m->face_count > m->face_cap || m->edge_count > m->edge_cap ||
        m->loose_count > m->loose_cap)
        return broken(why, cap, "a count is over its capacity");
    if (m->vert_count && (!m->co || !m->vsel)) return broken(why, cap, "the vertex arrays are missing");
    if (m->loop_count && (!m->loops || !m->uv)) return broken(why, cap, "the corner arrays are missing");
    if (m->face_count && (!m->face_start || !m->face_size || !m->face_mat)) return broken(why, cap, "the face arrays are missing");
    if ((m->edge_count && (!m->edges || !m->eflag)) || (m->loose_count && !m->loose)) return broken(why, cap, "the edge arrays are missing");
    uint64_t at = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (m->face_size[f] < 3) return broken(why, cap, "face %u has %u corners", f, m->face_size[f]);
        if (m->face_start[f] != at || at + m->face_size[f] > m->loop_count)
            return broken(why, cap, "face %u starts at corner %u, expected %u of %u", f, m->face_start[f], (uint32_t)at, m->loop_count);
        at += m->face_size[f];
    }
    if (at != m->loop_count) return broken(why, cap, "%u corners, the faces use %u", m->loop_count, (uint32_t)at);
    for (uint32_t l = 0; l < m->loop_count; l++)
        if (m->loops[l] >= m->vert_count) return broken(why, cap, "corner %u is vertex %u, the mesh has %u vertices", l, m->loops[l], m->vert_count);
    for (uint32_t e = 0; e < m->edge_count + m->loose_count; e++) {
        const uint32_t* v = e < m->edge_count ? m->edges[e] : m->loose[e - m->edge_count];
        if (v[0] >= m->vert_count || v[1] >= m->vert_count)
            return broken(why, cap, "edge %u joins vertex %u and %u, the mesh has %u vertices", e, v[0], v[1], m->vert_count);
    }
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (!isfinite(m->co[v].x) || !isfinite(m->co[v].y) || !isfinite(m->co[v].z)) return broken(why, cap, "vertex %u is not finite", v);
    return true;
}

// --- Topology and stability --------------------------------------------------------------------------------------------

int mcp_topo_check(McpCall* c, const Mesh* m) {
    const JsonValue* v = mcp_arg(c, "topo");
    if (!v) return 0;
    if (v->type == JSON_NUMBER && v->num == (double)m->topo_stamp) return 0;
    mcp_fail(c, "the indices are from topo %.0f, the mesh is at topo %u now (its elements changed): call get_mesh again", json_num(v, -1),
             m->topo_stamp);
    return 1;
}

static void* copy_of(const void* p, size_t bytes) {
    void* d = malloc(bytes ? bytes : 1);
    if (d && bytes) memcpy(d, p, bytes);
    return d;
}

bool mcp_mesh_keep_take(const Mesh* m, McpMeshKeep* k) {
    memset(k, 0, sizeof *k);
    k->co = copy_of(m->co, sizeof *m->co * m->vert_count);
    k->loops = copy_of(m->loops, sizeof *m->loops * m->loop_count);
    k->face_start = copy_of(m->face_start, sizeof *m->face_start * m->face_count);
    k->face_size = copy_of(m->face_size, sizeof *m->face_size * m->face_count);
    if (!k->co || !k->loops || !k->face_start || !k->face_size) {
        mcp_mesh_keep_free(k);
        return false;
    }
    k->vert_count = m->vert_count;
    k->loop_count = m->loop_count;
    k->face_count = m->face_count;
    return true;
}

void mcp_mesh_keep_compare(const McpMeshKeep* k, const Mesh* m, bool* verts_kept, bool* faces_kept) {
    *verts_kept = m->vert_count >= k->vert_count && (!k->vert_count || memcmp(m->co, k->co, sizeof *m->co * k->vert_count) == 0);
    bool faces = m->face_count >= k->face_count;
    for (uint32_t f = 0; faces && f < k->face_count; f++)
        faces = m->face_size[f] == k->face_size[f] &&
                memcmp(m->loops + m->face_start[f], k->loops + k->face_start[f], sizeof *m->loops * k->face_size[f]) == 0;
    *faces_kept = faces;
}

void mcp_mesh_keep_free(McpMeshKeep* k) {
    free(k->co);
    free(k->loops);
    free(k->face_start);
    free(k->face_size);
    memset(k, 0, sizeof *k);
}

// --- Selection ------------------------------------------------------------------------------------------------------------

static void select_begin(Mesh* m, int mode) {
    if (mode == MCP_SEL_SET && m->vert_count) memset(m->vsel, 0, sizeof *m->vsel * m->vert_count);
    m->overlay_dirty = true;
}

void mcp_mesh_select_verts(Mesh* m, const uint32_t* v, uint32_t n, int mode) {
    select_begin(m, mode);
    for (uint32_t i = 0; i < n; i++)
        if (v[i] < m->vert_count) m->vsel[v[i]] = mode != MCP_SEL_REMOVE;
}

void mcp_mesh_select_edges(Mesh* m, const uint32_t* e, uint32_t n, int mode) {
    select_begin(m, mode);
    for (uint32_t i = 0; i < n; i++) {
        uint32_t a, b;
        if (mesh_edge_verts(m, e[i], &a, &b)) m->vsel[a] = m->vsel[b] = mode != MCP_SEL_REMOVE;
    }
}

void mcp_mesh_select_faces(Mesh* m, const uint32_t* f, uint32_t n, int mode) {
    select_begin(m, mode);
    for (uint32_t i = 0; i < n; i++)
        if (f[i] < m->face_count)
            for (uint32_t l = 0; l < m->face_size[f[i]]; l++) m->vsel[m->loops[m->face_start[f[i]] + l]] = mode != MCP_SEL_REMOVE;
}

uint32_t mcp_mesh_implied_faces(const Mesh* m, const uint32_t* asked, uint32_t n, uint32_t* extra, uint32_t cap) {
    uint8_t* is_asked = calloc(m->face_count ? m->face_count : 1, 1);
    if (!is_asked) return 0;
    for (uint32_t i = 0; i < n; i++)
        if (asked[i] < m->face_count) is_asked[asked[i]] = 1;
    uint32_t count = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (is_asked[f] || !mesh_face_selected(m, f)) continue;
        if (count < cap) extra[count] = f;
        count++;
    }
    free(is_asked);
    return count;
}

void mcp_jw_selected(JsonWriter* w, const Mesh* m) {
    bool truncated = false;
    jw_key(w, "selected");
    jw_obj_begin(w);
    for (int faces = 0; faces < 2; faces++) {
        jw_key(w, faces ? "faces" : "verts");
        jw_arr_begin(w);
        uint32_t listed = 0, n = faces ? m->face_count : m->vert_count;
        for (uint32_t i = 0; i < n; i++) {
            if (!(faces ? mesh_face_selected(m, i) : m->vsel[i])) continue;
            if (listed == MCP_SELECTED_LIST_MAX) {
                truncated = true;
                break;
            }
            jw_int(w, i);
            listed++;
        }
        jw_arr_end(w);
    }
    if (truncated) jw_kbool(w, "truncated", true);
    jw_obj_end(w);
}

// --- Arguments ----------------------------------------------------------------------------------------------------------

bool mcp_arg_floats(McpCall* c, const char* key, uint32_t per, uint32_t max_items, float** out, uint32_t* items) {
    *out = NULL;
    *items = 0;
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return false;
    if (v->type != JSON_ARRAY) {
        mcp_fail(c, "\"%s\" must be a flat array of numbers, %u per element", key, per);
        return false;
    }
    if (v->count % per) {
        mcp_fail(c, "\"%s\" has %u numbers: %u per element (a flat array, no nested lists)", key, v->count, per);
        return false;
    }
    if (v->count / per > max_items) {
        mcp_fail(c, "\"%s\" has %u elements: at most %u per call, send it in several calls", key, v->count / per, max_items);
        return false;
    }
    float* a = malloc(sizeof *a * (v->count ? v->count : 1));
    if (!a) {
        mcp_fail(c, "out of memory reading \"%s\": send less per call", key);
        return false;
    }
    for (uint32_t i = 0; i < v->count; i++) {
        const JsonValue* x = &v->items[i];
        float f = x->type == JSON_NUMBER ? (float)x->num : 0.0f;
        if (x->type != JSON_NUMBER || !good_number(f)) {
            mcp_fail(c, x->type != JSON_NUMBER ? "%s[%u] is not a number (a flat array: %u numbers per element)"
                                               : "%s[%u] is not finite or is over 1e6 (%u numbers per element)",
                     key, i, per);
            free(a);
            return false;
        }
        a[i] = f;
    }
    *out = a;
    *items = v->count / per;
    return true;
}

// A whole number 0 .. UINT32_MAX - 1.
static bool whole(const JsonValue* x, uint32_t* out) {
    if (!x || x->type != JSON_NUMBER || !(x->num >= 0) || x->num >= 4294967295.0 || x->num != floor(x->num)) return false;
    *out = (uint32_t)x->num;
    return true;
}

bool mcp_arg_indices(McpCall* c, const char* key, uint32_t limit, uint32_t max_count, bool unique, uint32_t** out, uint32_t* count) {
    *out = NULL;
    *count = 0;
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return false;
    if (v->type != JSON_ARRAY) {
        mcp_fail(c, "\"%s\" must be an array of indices", key);
        return false;
    }
    if (v->count > max_count) {
        mcp_fail(c, "\"%s\" has %u indices: at most %u per call", key, v->count, max_count);
        return false;
    }
    uint32_t* a = malloc(sizeof *a * (v->count ? v->count : 1));
    uint8_t* seen = unique ? calloc(limit ? limit : 1, 1) : NULL;
    if (!a || (unique && !seen)) {
        free(a);
        free(seen);
        mcp_fail(c, "out of memory reading \"%s\": send less per call", key);
        return false;
    }
    bool ok = true;
    for (uint32_t i = 0; ok && i < v->count; i++) {
        uint32_t x = 0;
        if (!whole(&v->items[i], &x) || x >= limit) {
            if (limit)
                mcp_fail(c, "%s[%u] is %g: a whole number from 0 to %u (there are %u; get_mesh lists them)", key, i, json_num(&v->items[i], -1),
                         limit - 1, limit);
            else mcp_fail(c, "%s[%u]: there is no element of this kind to index (get_mesh has the counts)", key, i);
            ok = false;
        } else if (seen && seen[x]) {
            mcp_fail(c, "%s[%u] repeats index %u: each one once", key, i, x);
            ok = false;
        } else {
            if (seen) seen[x] = 1;
            a[i] = x;
        }
    }
    free(seen);
    if (!ok) {
        free(a);
        return false;
    }
    *out = a;
    *count = v->count;
    return true;
}

bool mcp_arg_faces(McpCall* c, const char* key, uint32_t** sizes, uint32_t** loops, uint32_t* face_count, uint32_t* loop_count) {
    *sizes = *loops = NULL;
    *face_count = *loop_count = 0;
    const JsonValue* v = mcp_arg(c, key);
    if (!v) return false;
    const JsonValue *js = NULL, *ji = NULL;
    if (v->type == JSON_OBJECT) {
        js = json_get(v, "sizes");
        ji = json_get(v, "idx");
    }
    bool flat = js && ji && js->type == JSON_ARRAY && ji->type == JSON_ARRAY;
    if (!flat && v->type != JSON_ARRAY) {
        mcp_fail(c, "\"%s\": [[a,b,c,...], ...] or {\"sizes\":[...], \"idx\":[...]}", key);
        return false;
    }
    uint32_t nf = flat ? js->count : v->count;
    if (nf > MCP_MESH_MAX_FACES) {
        mcp_fail(c, "\"%s\" has %u faces: at most %u", key, nf, MCP_MESH_MAX_FACES);
        return false;
    }
    uint32_t* s = malloc(sizeof *s * (nf ? nf : 1));
    if (!s) {
        mcp_fail(c, "out of memory reading \"%s\"", key);
        return false;
    }
    uint64_t total = 0;
    for (uint32_t f = 0; f < nf; f++) {
        uint32_t n = 0;
        bool ok = flat ? whole(&js->items[f], &n) : v->items[f].type == JSON_ARRAY;
        if (ok && !flat) n = v->items[f].count;
        if (!ok) mcp_fail(c, flat ? "%s.sizes[%u] is not a whole number" : "%s[%u] is not a list of vertex indices", key, f);
        else if (n < 3) mcp_fail(c, "%s[%u] has %u corners: a face needs at least 3", key, f, n), ok = false;
        else if (n > MCP_MESH_MAX_FACE_SIZE) mcp_fail(c, "%s[%u] has %u corners: at most %u", key, f, n, MCP_MESH_MAX_FACE_SIZE), ok = false;
        total += n;
        if (ok && total > MCP_MESH_MAX_LOOPS) mcp_fail(c, "\"%s\" has too many corners: at most %u", key, MCP_MESH_MAX_LOOPS), ok = false;
        if (!ok) {
            free(s);
            return false;
        }
        s[f] = n;
    }
    if (flat && ji->count != total) {
        mcp_fail(c, "%s.sizes add up to %u but idx has %u numbers: they must match", key, (uint32_t)total, ji->count);
        free(s);
        return false;
    }
    uint32_t* l = malloc(sizeof *l * (total ? (size_t)total : 1));
    if (!l) {
        mcp_fail(c, "out of memory reading \"%s\"", key);
        free(s);
        return false;
    }
    uint32_t at = 0;
    for (uint32_t f = 0; f < nf; f++)
        for (uint32_t i = 0; i < s[f]; i++, at++) {
            const JsonValue* x = flat ? &ji->items[at] : &v->items[f].items[i];
            if (!whole(x, &l[at])) {
                mcp_fail(c, "%s[%u][%u] is not a vertex index (a whole number from 0)", key, f, i);
                free(s);
                free(l);
                return false;
            }
        }
    *sizes = s;
    *loops = l;
    *face_count = nf;
    *loop_count = at;
    return true;
}

Mesh* mcp_need_mesh(McpCall* c, const char* key, bool edit_topology, int* obj, int* mesh) {
    int i;
    if (mcp_need_object(c, key, &i)) return NULL;
    Scene* s = c->host->scene;
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || !s->meshes[o->mesh].used) {
        mcp_fail(c, "\"%s\" is not a mesh object: mesh tools take MESH objects (list_objects with type MESH)", o->name);
        return NULL;
    }
    Mesh* m = &s->meshes[o->mesh];
    char why[200];
    if (!mcp_mesh_check(m, why, sizeof why)) {
        mcp_fail(c, "the mesh of \"%s\" is corrupted (%s): take back the last change with undo, or delete the object and make it again with create_mesh",
                 o->name, why);
        return NULL;
    }
    if (edit_topology && multires_levels(m) > 0) {
        mcp_fail(c, "\"%s\" has %d Multires levels: apply or delete the Multires first", o->name, multires_levels(m));
        return NULL;
    }
    if (obj) *obj = i;
    if (mesh) *mesh = o->mesh;
    return m;
}

int mcp_arg_evaluated(McpCall* c) {
    const JsonValue* v = mcp_arg(c, "evaluated");
    if (!v || v->type == JSON_NULL || v->type == JSON_FALSE) return 0;
    if (v->type == JSON_TRUE) return 1;
    mcp_fail(c, "\"evaluated\" is true or false");
    return -1;
}

const Mesh* mcp_need_evaluated(McpCall* c, int obj) {
    Scene* s = c->host->scene;
    scene_evaluate(s, -1);
    const Mesh* m = object_eval_mesh(s, &s->objects[obj]);
    if (!m) {
        mcp_fail(c, "\"%s\" has no evaluated mesh: leave \"evaluated\" out", s->objects[obj].name);
        return NULL;
    }
    if (m->vert_count > MCP_EVAL_MAX_VERTS || m->loop_count > MCP_EVAL_MAX_LOOPS) {
        mcp_fail(c, "the evaluated mesh of \"%s\" has %u vertices and %u face corners, over what can be read (%u / %u): lower the "
                    "Subdivision levels or the Array count (set_modifier settings, or viewport false), or read the base mesh (leave \"evaluated\" out)",
                 s->objects[obj].name, m->vert_count, m->loop_count, MCP_EVAL_MAX_VERTS, MCP_EVAL_MAX_LOOPS);
        return NULL;
    }
    return m;
}

void mcp_jw_shared_with(JsonWriter* w, const Scene* s, int mesh, int except_obj) {
    bool open = false;
    for (int i = 0; i < s->object_count; i++) {
        if (i == except_obj || s->objects[i].type != OBJ_MESH || s->objects[i].mesh != mesh) continue;
        if (!open) {
            jw_key(w, "shared_with");
            jw_arr_begin(w);
            open = true;
        }
        jw_str(w, s->objects[i].name);
    }
    if (open) jw_arr_end(w);
}

bool mcp_arg_space(McpCall* c, const Scene* s, int obj, bool* world, mat4* to_world, mat4* to_local) {
    const char* sp = mcp_arg_str(c, "space", "local");
    *to_world = *to_local = mat4_identity();
    *world = strcmp(sp, "world") == 0;
    if (!*world) {
        if (strcmp(sp, "local") == 0) return true;
        mcp_fail(c, "\"space\": \"local\" (the mesh's own coordinates) or \"world\"");
        return false;
    }
    scene_update_world(c->host->scene);
    *to_world = object_matrix(&s->objects[obj]);
    // a flat scale, tested on the axes: the determinant alone would also refuse tiny but valid scales
    for (int a = 0; a < 3; a++) {
        const float* col = to_world->m + 4 * a;
        if (col[0] * col[0] + col[1] * col[1] + col[2] * col[2] < 1e-16f) {
            mcp_fail(c, "\"%s\" has scale 0 on the %c axis: world coordinates can't be turned back into its mesh (use space \"local\" or fix the scale)",
                     s->objects[obj].name, 'X' + a);
            return false;
        }
    }
    if (!mat4_inverse(*to_world, to_local)) {
        mcp_fail(c, "the transform of \"%s\" can't be inverted: use space \"local\" or fix its scale", s->objects[obj].name);
        return false;
    }
    return true;
}

#include "uv_edit.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"
#include "uv.h"

static bool same_uv(const float* a, const float* b) { return fabsf(a[0] - b[0]) < 1e-5f && fabsf(a[1] - b[1]) < 1e-5f; }

static void set_sel(Mesh* m, uint32_t l, bool select) {
    m->lflag[l] = (uint8_t)(select ? m->lflag[l] | MESH_LOOP_UV_SELECT : m->lflag[l] & ~MESH_LOOP_UV_SELECT);
}

uint32_t uvedit_visible_faces(const Mesh* m, bool all_faces, bool* out) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        out[f] = all_faces || mesh_face_selected(m, f);
        n += out[f] ? 1 : 0;
    }
    return n;
}

uint32_t uvedit_nearest_loop(const Mesh* m, const bool* vis, float u, float v, float max_dist) {
    uint32_t best = UINT32_MAX;
    float bd = max_dist * max_dist;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t l = m->face_start[f] + k;
            float du = m->uv[l][0] - u, dv = m->uv[l][1] - v, d = du * du + dv * dv;
            if (d <= bd) { // ties: the later corner (drawn on top)
                bd = d;
                best = l;
            }
        }
    }
    return best;
}

static float seg_dist2(float px, float py, const float* a, const float* b) {
    float dx = b[0] - a[0], dy = b[1] - a[1], len = dx * dx + dy * dy;
    float t = len > 0.0f ? ((px - a[0]) * dx + (py - a[1]) * dy) / len : 0.0f;
    t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
    float x = a[0] + dx * t - px, y = a[1] + dy * t - py;
    return x * x + y * y;
}

uint32_t uvedit_nearest_edge(const Mesh* m, const bool* vis, float u, float v, float max_dist) {
    uint32_t best = UINT32_MAX;
    float bd = max_dist * max_dist;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 0; k < n; k++) {
            float d = seg_dist2(u, v, m->uv[s + k], m->uv[s + (k + 1) % n]);
            if (d <= bd) {
                bd = d;
                best = s + k;
            }
        }
    }
    return best;
}

uint32_t uvedit_face_at(const Mesh* m, const bool* vis, float u, float v) {
    uint32_t hit = UINT32_MAX;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool in = false;
        for (uint32_t i = 0, j = n - 1; i < n; j = i++) { // even-odd rule
            const float* a = m->uv[s + i];
            const float* b = m->uv[s + j];
            if ((a[1] > v) != (b[1] > v) && u < (b[0] - a[0]) * (v - a[1]) / (b[1] - a[1]) + a[0]) in = !in;
        }
        if (in) hit = f;
    }
    return hit;
}

bool uvedit_face_selected(const Mesh* m, uint32_t f) {
    for (uint32_t k = 0; k < m->face_size[f]; k++)
        if (!uvedit_loop_selected(m, m->face_start[f] + k)) return false;
    return true;
}

void uvedit_select_all(Mesh* m, const bool* vis, int action) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t l = m->face_start[f] + k;
            set_sel(m, l, action == 0 ? true : (action == 1 ? false : !uvedit_loop_selected(m, l)));
        }
    }
}

// The seeds and every visible corner of the same vertex at the same UV get the selection state.
static void select_sticky(Mesh* m, const bool* vis, const uint32_t* seeds, uint32_t ns, bool select) {
    uint32_t* head = malloc(sizeof *head * (m->vert_count ? m->vert_count : 1));
    uint32_t* next = malloc(sizeof *next * (ns ? ns : 1));
    if (!head || !next) {
        free(head);
        free(next);
        for (uint32_t i = 0; i < ns; i++) set_sel(m, seeds[i], select);
        return;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) head[v] = UINT32_MAX;
    for (uint32_t i = 0; i < ns; i++) {
        uint32_t v = m->loops[seeds[i]];
        next[i] = head[v];
        head[v] = i;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t l = m->face_start[f] + k;
            for (uint32_t i = head[m->loops[l]]; i != UINT32_MAX; i = next[i])
                if (same_uv(m->uv[l], m->uv[seeds[i]])) {
                    set_sel(m, l, select);
                    break;
                }
        }
    }
    free(head);
    free(next);
}

void uvedit_select_loop(Mesh* m, const bool* vis, uint32_t l, bool select) {
    if (l < m->loop_count) select_sticky(m, vis, &l, 1, select);
}

void uvedit_select_edge(Mesh* m, const bool* vis, uint32_t l, bool select) {
    if (l >= m->loop_count) return;
    uint32_t f = 0;
    while (f + 1 < m->face_count && m->face_start[f + 1] <= l) f++; // the face of loop l (faces are in loop order)
    uint32_t seeds[2] = { l, mesh_loop_next(m, f, l) };
    select_sticky(m, vis, seeds, 2, select);
}

void uvedit_select_face(Mesh* m, const bool* vis, uint32_t f, bool select) {
    if (f >= m->face_count) return;
    uint32_t seeds[64], n = m->face_size[f] < 64 ? m->face_size[f] : 64;
    for (uint32_t k = 0; k < n; k++) seeds[k] = m->face_start[f] + k;
    select_sticky(m, vis, seeds, n, select);
}

static void select_islands(Mesh* m, const bool* vis, const bool* islands, const int* id) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f] || id[f] < 0 || !islands[id[f]]) continue;
        for (uint32_t k = 0; k < m->face_size[f]; k++) set_sel(m, m->face_start[f] + k, true);
    }
}

void uvedit_select_island(Mesh* m, const bool* vis, uint32_t f, bool select) {
    if (f >= m->face_count) return;
    int* id = malloc(sizeof *id * m->face_count);
    if (!id) return;
    uv_islands(m, vis, id);
    int want = id[f];
    for (uint32_t g = 0; g < m->face_count; g++) {
        if (!vis[g] || id[g] != want) continue;
        for (uint32_t k = 0; k < m->face_size[g]; k++) set_sel(m, m->face_start[g] + k, select);
    }
    free(id);
}

void uvedit_select_linked(Mesh* m, const bool* vis) {
    int* id = malloc(sizeof *id * (m->face_count ? m->face_count : 1));
    if (!id) return;
    int n = uv_islands(m, vis, id);
    bool* any = calloc(n ? (size_t)n : 1, sizeof *any);
    if (any) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!vis[f] || id[f] < 0) continue;
            for (uint32_t k = 0; k < m->face_size[f]; k++)
                if (uvedit_loop_selected(m, m->face_start[f] + k)) any[id[f]] = true;
        }
        select_islands(m, vis, any, id);
    }
    free(any);
    free(id);
}

uint32_t uvedit_select_box(Mesh* m, const bool* vis, int mode, float u0, float v0, float u1, float v1, bool select) {
    float lo_u = fminf(u0, u1), hi_u = fmaxf(u0, u1), lo_v = fminf(v0, v1), hi_v = fmaxf(v0, v1);
    uint32_t n = 0;
    if (mode == UVSEL_VERTEX || mode == UVSEL_EDGE) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!vis[f]) continue;
            for (uint32_t k = 0; k < m->face_size[f]; k++) {
                uint32_t l = m->face_start[f] + k;
                const float* p = m->uv[l];
                if (p[0] < lo_u || p[0] > hi_u || p[1] < lo_v || p[1] > hi_v) continue;
                set_sel(m, l, select);
                n++;
            }
        }
        return n;
    }
    int* id = mode == UVSEL_ISLAND ? malloc(sizeof *id * m->face_count) : NULL;
    int ni = id ? uv_islands(m, vis, id) : 0;
    bool* hit = id ? calloc(ni ? (size_t)ni : 1, sizeof *hit) : NULL;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        float cu = 0.0f, cv = 0.0f;
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            cu += m->uv[m->face_start[f] + k][0];
            cv += m->uv[m->face_start[f] + k][1];
        }
        cu /= (float)m->face_size[f];
        cv /= (float)m->face_size[f];
        if (cu < lo_u || cu > hi_u || cv < lo_v || cv > hi_v) continue;
        n++;
        if (hit && id[f] >= 0) hit[id[f]] = true;
        else if (!id) uvedit_select_face(m, vis, f, select);
    }
    if (hit) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!vis[f] || id[f] < 0 || !hit[id[f]]) continue;
            for (uint32_t k = 0; k < m->face_size[f]; k++) set_sel(m, m->face_start[f] + k, select);
        }
    }
    free(hit);
    free(id);
    return n;
}

uint32_t uvedit_selected_loops(const Mesh* m, const bool* vis, uint32_t** out) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (vis[f])
            for (uint32_t k = 0; k < m->face_size[f]; k++) n += uvedit_loop_selected(m, m->face_start[f] + k) ? 1 : 0;
    *out = NULL;
    if (!n) return 0;
    uint32_t* list = malloc(sizeof *list * n);
    if (!list) return 0;
    uint32_t i = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (vis[f])
            for (uint32_t k = 0; k < m->face_size[f]; k++)
                if (uvedit_loop_selected(m, m->face_start[f] + k)) list[i++] = m->face_start[f] + k;
    *out = list;
    return n;
}

static bool bounds(const Mesh* m, const bool* vis, bool selected, float lo[2], float hi[2]) {
    lo[0] = lo[1] = FLT_MAX;
    hi[0] = hi[1] = -FLT_MAX;
    bool any = false;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!vis[f]) continue;
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t l = m->face_start[f] + k;
            if (selected && !uvedit_loop_selected(m, l)) continue;
            for (int c = 0; c < 2; c++) {
                lo[c] = fminf(lo[c], m->uv[l][c]);
                hi[c] = fmaxf(hi[c], m->uv[l][c]);
            }
            any = true;
        }
    }
    return any;
}

bool uvedit_selection_bounds(const Mesh* m, const bool* vis, float lo[2], float hi[2]) { return bounds(m, vis, true, lo, hi); }
bool uvedit_bounds(const Mesh* m, const bool* vis, float lo[2], float hi[2]) { return bounds(m, vis, false, lo, hi); }

uint32_t uvedit_select_pinned(Mesh* m, const bool* vis) {
    uint32_t n = 0;
    if (!m->lflag) return 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (vis && !vis[f]) continue;
        for (uint32_t k = 0; k < m->face_size[f]; k++) {
            uint32_t l = m->face_start[f] + k;
            if (!(m->lflag[l] & MESH_LOOP_UV_PIN)) continue;
            uvedit_select_loop(m, vis, l, true);
            n++;
        }
    }
    return n;
}

uint32_t uvedit_set_pin(Mesh* m, const bool* vis, bool pin) {
    uint32_t* l = NULL;
    uint32_t n = uvedit_selected_loops(m, vis, &l);
    for (uint32_t i = 0; i < n; i++)
        m->lflag[l[i]] = (uint8_t)(pin ? m->lflag[l[i]] | MESH_LOOP_UV_PIN : m->lflag[l[i]] & ~MESH_LOOP_UV_PIN);
    free(l);
    return n;
}

// Applies fn to every selected corner with the selection's center (bounds) and average.
static uint32_t each_selected(Mesh* m, const bool* vis, int op, int arg) {
    uint32_t* l = NULL;
    uint32_t n = uvedit_selected_loops(m, vis, &l);
    if (!n) return 0;
    float lo[2], hi[2], c[2], avg[2] = { 0, 0 };
    uvedit_selection_bounds(m, vis, lo, hi);
    c[0] = (lo[0] + hi[0]) * 0.5f;
    c[1] = (lo[1] + hi[1]) * 0.5f;
    for (uint32_t i = 0; i < n; i++) {
        avg[0] += m->uv[l[i]][0] / (float)n;
        avg[1] += m->uv[l[i]][1] / (float)n;
    }
    for (uint32_t i = 0; i < n; i++) {
        float* p = m->uv[l[i]];
        switch (op) {
        case 0: p[arg] = 2.0f * c[arg] - p[arg]; break; // mirror
        case 1: {                                       // rotate 90
            float x = p[0] - c[0], y = p[1] - c[1];
            p[0] = c[0] + (arg ? -y : y);
            p[1] = c[1] + (arg ? x : -x);
            break;
        }
        case 2: p[arg] = avg[arg]; break; // align
        default:                          // weld
            p[0] = avg[0];
            p[1] = avg[1];
            break;
        }
    }
    free(l);
    mesh_uv_changed(m);
    return n;
}

uint32_t uvedit_mirror(Mesh* m, const bool* vis, int axis) { return each_selected(m, vis, 0, axis ? 1 : 0); }
uint32_t uvedit_rotate90(Mesh* m, const bool* vis, bool ccw) { return each_selected(m, vis, 1, ccw ? 1 : 0); }
uint32_t uvedit_align(Mesh* m, const bool* vis, int axis) { return each_selected(m, vis, 2, axis ? 1 : 0); }
uint32_t uvedit_weld(Mesh* m, const bool* vis) { return each_selected(m, vis, 3, 0); }

void uvedit_transform(Mesh* m, const uint32_t* loops, const float (*orig)[2], uint32_t n, const float pivot[2],
                      const float delta[2], float rot, const float scale[2]) {
    float c = cosf(rot), s = sinf(rot);
    for (uint32_t i = 0; i < n; i++) {
        float x = (orig[i][0] - pivot[0]) * scale[0], y = (orig[i][1] - pivot[1]) * scale[1];
        m->uv[loops[i]][0] = pivot[0] + c * x - s * y + delta[0];
        m->uv[loops[i]][1] = pivot[1] + s * x + c * y + delta[1];
    }
    mesh_uv_changed(m);
}

// ---------------------------------------------------------------------------
// Pivot points of the UV transform
// ---------------------------------------------------------------------------

static const Mesh* s_sort_mesh;
static const uint32_t* s_sort_loops;

// Corners in order of their vertex, then U, then V: the same UV point of a vertex ends up together.
static int corner_cmp(const void* pa, const void* pb) {
    uint32_t a = s_sort_loops[*(const uint32_t*)pa], b = s_sort_loops[*(const uint32_t*)pb];
    uint32_t va = s_sort_mesh->loops[a], vb = s_sort_mesh->loops[b];
    if (va != vb) return va < vb ? -1 : 1;
    for (int c = 0; c < 2; c++) {
        float x = s_sort_mesh->uv[a][c], y = s_sort_mesh->uv[b][c];
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

static uint32_t uf_find(uint32_t* p, uint32_t i) {
    while (p[i] != i) i = p[i] = p[p[i]];
    return i;
}

static uint32_t face_of_loop(const Mesh* m, uint32_t l) {
    uint32_t lo = 0, hi = m->face_count; // the last face starting at or before l
    while (hi - lo > 1) {
        uint32_t mid = (lo + hi) / 2;
        if (m->face_start[mid] <= l) lo = mid;
        else hi = mid;
    }
    return lo;
}

bool uvedit_pivots(const Mesh* m, const uint32_t* loops, uint32_t n, int pivot, float (*centers)[2], float common[2]) {
    common[0] = common[1] = 0.0f;
    if (!n) return true;
    uint32_t* order = malloc(sizeof *order * n);
    uint32_t* parent = malloc(sizeof *parent * n);
    bool* first = malloc(sizeof *first * n); // the first corner of its UV point (counted once)
    float(*sum)[3] = calloc(n, sizeof *sum);  // per island root: u, v, points
    if (!order || !parent || !first || !sum) {
        free(order), free(parent), free(first), free(sum);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) order[i] = parent[i] = i;
    s_sort_mesh = m;
    s_sort_loops = loops;
    qsort(order, n, sizeof *order, corner_cmp);
    for (uint32_t k = 0; k < n; k++) {
        uint32_t i = order[k];
        first[i] = true;
        if (k == 0) continue;
        uint32_t j = order[k - 1], a = loops[i], b = loops[j];
        if (m->loops[a] == m->loops[b] && fabsf(m->uv[a][0] - m->uv[b][0]) < 1e-6f && fabsf(m->uv[a][1] - m->uv[b][1]) < 1e-6f) {
            first[i] = false;
            uint32_t ri = uf_find(parent, i), rj = uf_find(parent, j);
            if (ri != rj) parent[ri] = rj;
        }
    }
    for (uint32_t i = 1; i < n; i++) // the corners of one face are one piece
        if (face_of_loop(m, loops[i]) == face_of_loop(m, loops[i - 1])) {
            uint32_t ri = uf_find(parent, i), rj = uf_find(parent, i - 1);
            if (ri != rj) parent[ri] = rj;
        }
    float lo[2] = { FLT_MAX, FLT_MAX }, hi[2] = { -FLT_MAX, -FLT_MAX }, all[3] = { 0, 0, 0 };
    for (uint32_t i = 0; i < n; i++) {
        const float* uv = m->uv[loops[i]];
        for (int c = 0; c < 2; c++) {
            lo[c] = fminf(lo[c], uv[c]);
            hi[c] = fmaxf(hi[c], uv[c]);
        }
        if (!first[i]) continue;
        float* s = sum[uf_find(parent, i)];
        s[0] += uv[0], s[1] += uv[1], s[2] += 1.0f;
        all[0] += uv[0], all[1] += uv[1], all[2] += 1.0f;
    }
    float median[2] = { all[0] / all[2], all[1] / all[2] };
    if (pivot == PIVOT_BOUNDS) {
        common[0] = (lo[0] + hi[0]) * 0.5f;
        common[1] = (lo[1] + hi[1]) * 0.5f;
    } else {
        common[0] = median[0];
        common[1] = median[1];
    }
    for (uint32_t i = 0; i < n; i++) {
        const float* s = sum[uf_find(parent, i)];
        centers[i][0] = pivot == PIVOT_INDIVIDUAL ? s[0] / s[2] : common[0];
        centers[i][1] = pivot == PIVOT_INDIVIDUAL ? s[1] / s[2] : common[1];
    }
    free(order), free(parent), free(first), free(sum);
    return true;
}

void uvedit_transform_each(Mesh* m, const uint32_t* loops, const float (*orig)[2], uint32_t n, const float (*centers)[2],
                           const float delta[2], float rot, const float scale[2]) {
    float c = cosf(rot), s = sinf(rot);
    for (uint32_t i = 0; i < n; i++) {
        float x = (orig[i][0] - centers[i][0]) * scale[0], y = (orig[i][1] - centers[i][1]) * scale[1];
        m->uv[loops[i]][0] = centers[i][0] + c * x - s * y + delta[0];
        m->uv[loops[i]][1] = centers[i][1] + s * x + c * y + delta[1];
    }
    mesh_uv_changed(m);
}

uint32_t uvedit_mark_seams(Mesh* m, const bool* vis, bool seam) {
    uint32_t* le = mesh_loop_edges(m);
    if (!le || !m->eflag) {
        free(le);
        return 0;
    }
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (vis && !vis[f]) continue;
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            uint32_t l = s + i, e = le[l];
            if (e == UINT32_MAX || !uvedit_loop_selected(m, l) || !uvedit_loop_selected(m, s + (i + 1) % k)) continue;
            if (mesh_edge_seam(m, e) == seam) continue;
            m->eflag[e] = (uint8_t)(seam ? m->eflag[e] | MESH_EDGE_SEAM : m->eflag[e] & ~MESH_EDGE_SEAM);
            n++;
        }
    }
    free(le);
    if (n) m->overlay_dirty = true;
    return n;
}

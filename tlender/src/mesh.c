#include "mesh.h"
#include "skin_layers.h"
#include "mod_mesh.h"
#include "platform.h"
#include "tasks.h"
#include "shapekey.h"
#include "sculpt.h"
#include "mesh_attr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void* grow(void* p, uint32_t* cap, uint32_t need, size_t elem) {
    if (need <= *cap) return p;
    uint32_t c = *cap ? *cap : 16;
    while (c < need) c *= 2;
    void* np = realloc(p, (size_t)c * elem);
    if (!np) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    *cap = c;
    return np;
}

// ---------------------------------------------------------------------------
// Edge hash map: (lo, hi) vertex pair -> edge index
// ---------------------------------------------------------------------------

typedef struct EdgeMap {
    uint64_t* keys;
    uint32_t* vals;
    uint32_t cap; // power of two
} EdgeMap;

static void em_init(EdgeMap* em, uint32_t expected) {
    uint32_t cap = 16;
    while (cap < expected * 2) cap *= 2;
    em->cap = cap;
    em->keys = malloc(sizeof *em->keys * cap);
    em->vals = malloc(sizeof *em->vals * cap);
    for (uint32_t i = 0; i < cap; i++) em->keys[i] = UINT64_MAX;
}

static void em_free(EdgeMap* em) {
    free(em->keys);
    free(em->vals);
    memset(em, 0, sizeof *em);
}

static uint64_t edge_key(uint32_t a, uint32_t b) {
    uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
    return ((uint64_t)lo << 32) | hi;
}

static uint32_t em_slot(const EdgeMap* em, uint64_t key) {
    uint64_t h = key * 0x9E3779B97F4A7C15ull;
    uint32_t i = (uint32_t)(h >> 32) & (em->cap - 1);
    while (em->keys[i] != UINT64_MAX && em->keys[i] != key) i = (i + 1) & (em->cap - 1);
    return i;
}

// Returns the existing value, or stores and returns new_val.
static uint32_t em_get_or_add(EdgeMap* em, uint32_t a, uint32_t b, uint32_t new_val, bool* added) {
    uint64_t key = edge_key(a, b);
    uint32_t i = em_slot(em, key);
    if (em->keys[i] == key) {
        *added = false;
        return em->vals[i];
    }
    em->keys[i] = key;
    em->vals[i] = new_val;
    *added = true;
    return new_val;
}

static uint32_t em_get(const EdgeMap* em, uint32_t a, uint32_t b) {
    uint64_t key = edge_key(a, b);
    uint32_t i = em_slot(em, key);
    return em->keys[i] == key ? em->vals[i] : UINT32_MAX;
}

// ---------------------------------------------------------------------------
// Construction
// ---------------------------------------------------------------------------

void mesh_reset(Mesh* m) {
    memset(m, 0, sizeof *m);
    m->used = true;
    m->auto_smooth_angle = 30.0f * TL_PI / 180.0f;
    mesh_wnormal_defaults(&m->wn);
    m->gpu_dirty = true;
    m->overlay_dirty = true;
}

void mesh_free(Mesh* m) {
    free(m->co);
    free(m->vsel);
    free(m->loops);
    free(m->face_start);
    free(m->face_size);
    free(m->uv);
    free(m->lflag);
    free(m->face_mat);
    free(m->fflag);
    free(m->face_pick);
    free(m->loose);
    free(m->pick_names);
    free(m->edges);
    free(m->eflag);
    free(m->ecrease);
    free(m->ebweight);
    mod_cache_free(m->mod_cache);
    free(m->cage_co);
    free(m->cage_wco);
    free(m->cage_epoly);
    free(m->cage_quad);
    free(m->rverts);
    free(m->rindices);
    free(m->tri_face);
    free(m->corner_fan);
    free(m->corner_face);
    free(m->fan_start);
    free(m->fan_corners);
    free(m->fan_pairs);
    shapekeys_free(m->sk);
    sculpt_data_free(m->sd);
    mesh_attrs_free(m->attrs);
    skin_free(m->skl);
    for (int g = 0; g < m->vgroup_count; g++) free(m->vgroups[g].w);
    free(m->vgroups);
    free(m->infl_start);
    free(m->infl_group);
    free(m->infl_w);
    free(m->infl_bseg);
    free(m->infl_bblend);
    if (m->deform_layout) {
        free(m->deform_layout->gbone);
        free(m->deform_layout->gbase);
        free(m->deform_layout->gon);
        free(m->deform_layout);
    }
    if (m->deformed) {
        mesh_free(m->deformed);
        free(m->deformed);
    }
    mesh_partial_free(m);
    free(m->ov_sel_last); // the overlay's copies (its GPU buffers are released before)
    free(m->ov_dot_last);
    memset(m, 0, sizeof *m);
}

// Weight arrays follow the vertex capacity; new entries are 0 (not in the group).
static void grow_groups(Mesh* m, uint32_t old_cap, uint32_t new_cap) {
    if (new_cap <= old_cap) return;
    for (int g = 0; g < m->vgroup_count; g++) {
        float* w = realloc(m->vgroups[g].w, sizeof *w * new_cap);
        if (!w) {
            fprintf(stderr, "[Tlender] sem memória\n");
            abort();
        }
        memset(w + old_cap, 0, sizeof *w * (new_cap - old_cap));
        m->vgroups[g].w = w;
    }
}

uint32_t mesh_add_vert(Mesh* m, vec3 p) {
    uint32_t old_cap = m->vert_cap, cap = m->vert_cap;
    m->co = grow(m->co, &cap, m->vert_count + 1, sizeof *m->co);
    uint32_t cap2 = m->vert_cap;
    m->vsel = grow(m->vsel, &cap2, m->vert_count + 1, sizeof *m->vsel);
    grow_groups(m, old_cap, cap);
    shapekeys_grow(m, old_cap, cap);
    m->vert_cap = cap;
    m->co[m->vert_count] = p;
    m->vsel[m->vert_count] = true; // new geometry starts selected, like Blender's Add menu
    for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[m->vert_count] = 0.0f;
    shapekeys_vert_added(m, m->vert_count);
    m->vert_count++;
    if (m->sd) sculpt_data_vert_added(m); // the sculpt mask follows
    if (m->attrs) mesh_attrs_vert_added(m);
    return m->vert_count - 1;
}

// --- Vertex groups ------------------------------------------------------------------------------------------------

int mesh_vgroup_find(const Mesh* m, const char* name) {
    for (int g = 0; g < m->vgroup_count; g++)
        if (strcmp(m->vgroups[g].name, name) == 0) return g;
    return -1;
}

static void unique_group_name(const Mesh* m, int except, const char* base, char* out) {
    char stem[TL_VGROUP_NAME_LEN];
    snprintf(stem, sizeof stem, "%.55s", base && base[0] ? base : "Group");
    snprintf(out, TL_VGROUP_NAME_LEN, "%s", stem);
    for (int n = 1; n <= m->vgroup_count + 1; n++) {
        bool taken = false;
        for (int g = 0; g < m->vgroup_count && !taken; g++) taken = g != except && strcmp(m->vgroups[g].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_VGROUP_NAME_LEN, "%s.%03d", stem, n);
    }
}

int mesh_vgroup_add(Mesh* m, const char* name) {
    if (m->vgroup_count + 1 > m->vgroup_cap) {
        int cap = m->vgroup_cap ? m->vgroup_cap * 2 : 8;
        VertexGroup* g = realloc(m->vgroups, sizeof *g * (size_t)cap);
        if (!g) return -1;
        m->vgroups = g;
        m->vgroup_cap = cap;
    }
    VertexGroup* g = &m->vgroups[m->vgroup_count];
    g->w = calloc(m->vert_cap ? m->vert_cap : 1, sizeof *g->w);
    if (!g->w) return -1;
    unique_group_name(m, -1, name, g->name);
    m->vgroup_active = m->vgroup_count++;
    mesh_weights_changed(m);
    return m->vgroup_active;
}

void mesh_vgroup_remove(Mesh* m, int group) {
    if (group < 0 || group >= m->vgroup_count) return;
    free(m->vgroups[group].w);
    memmove(m->vgroups + group, m->vgroups + group + 1, sizeof *m->vgroups * (size_t)(m->vgroup_count - group - 1));
    m->vgroup_count--;
    if (m->vgroup_active >= m->vgroup_count) m->vgroup_active = m->vgroup_count - 1;
    if (m->vgroup_active < 0) m->vgroup_active = 0;
    mesh_weights_changed(m);
}

void mesh_vgroup_rename(Mesh* m, int group, const char* name) {
    if (group < 0 || group >= m->vgroup_count) return;
    char out[TL_VGROUP_NAME_LEN];
    unique_group_name(m, group, name, out);
    memcpy(m->vgroups[group].name, out, sizeof out);
    mesh_weights_changed(m);
}

float mesh_weight(const Mesh* m, int group, uint32_t vert) {
    if (group < 0 || group >= m->vgroup_count || vert >= m->vert_count) return 0.0f;
    return m->vgroups[group].w[vert];
}

void mesh_set_weight(Mesh* m, int group, uint32_t vert, float w) {
    if (group < 0 || group >= m->vgroup_count || vert >= m->vert_count) return;
    m->vgroups[group].w[vert] = clampf(w, 0.0f, 1.0f);
}

void mesh_weights_changed(Mesh* m) { m->weight_revision++; }

uint32_t mesh_weights_limit_total(Mesh* m, int limit, const uint8_t* mask, bool selected_only) {
    if (limit < 1 || m->vgroup_count <= limit) return 0;
    uint32_t changed = 0;
    int* in = malloc(sizeof *in * (size_t)m->vgroup_count);
    if (!in) return 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (selected_only && !m->vsel[v]) continue;
        int n = 0;
        for (int g = 0; g < m->vgroup_count; g++)
            if ((!mask || mask[g]) && m->vgroups[g].w[v] > 0.0f) in[n++] = g;
        if (n <= limit) continue;
        // the largest `limit` stay (the first of equal ones); the others leave their groups
        for (int i = 0; i < limit; i++) {
            int best = i;
            for (int j = i + 1; j < n; j++)
                if (m->vgroups[in[j]].w[v] > m->vgroups[in[best]].w[v]) best = j;
            int t = in[i];
            in[i] = in[best];
            in[best] = t;
        }
        for (int i = limit; i < n; i++) m->vgroups[in[i]].w[v] = 0.0f;
        changed++;
    }
    free(in);
    if (changed) mesh_weights_changed(m);
    return changed;
}

uint32_t mesh_weights_normalize(Mesh* m, const uint8_t* mask, bool selected_only) {
    uint32_t changed = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (selected_only && !m->vsel[v]) continue;
        float sum = 0.0f;
        for (int g = 0; g < m->vgroup_count; g++)
            if (!mask || mask[g]) sum += m->vgroups[g].w[v];
        if (sum <= 0.0f || fabsf(sum - 1.0f) < 1e-6f) continue;
        for (int g = 0; g < m->vgroup_count; g++)
            if (!mask || mask[g]) m->vgroups[g].w[v] = clampf(m->vgroups[g].w[v] / sum, 0.0f, 1.0f);
        changed++;
    }
    if (changed) mesh_weights_changed(m);
    return changed;
}

uint32_t mesh_vgroup_assign(Mesh* m, int group, float w) {
    if (group < 0 || group >= m->vgroup_count) return 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) {
            m->vgroups[group].w[v] = clampf(w, 0.0f, 1.0f);
            n++;
        }
    if (n) mesh_weights_changed(m);
    return n;
}

uint32_t mesh_vgroup_unassign(Mesh* m, int group, bool all_vertices) {
    uint32_t n = 0;
    for (int g = 0; g < m->vgroup_count; g++) {
        if (group >= 0 && g != group) continue;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if ((all_vertices || m->vsel[v]) && m->vgroups[g].w[v] != 0.0f) {
                m->vgroups[g].w[v] = 0.0f;
                n++;
            }
    }
    if (n) mesh_weights_changed(m);
    return n;
}

uint32_t mesh_vgroup_select(Mesh* m, int group, bool select) {
    if (group < 0 || group >= m->vgroup_count) return 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vgroups[group].w[v] > 0.0f && m->vsel[v] != select) {
            m->vsel[v] = select;
            n++;
        }
    if (n) m->overlay_dirty = true;
    return n;
}

uint32_t mesh_vgroup_vert_count(const Mesh* m, int group) {
    if (group < 0 || group >= m->vgroup_count) return 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) n += m->vgroups[group].w[v] > 0.0f ? 1 : 0;
    return n;
}

void mesh_update_influences(Mesh* m) {
    if (m->infl_valid && m->infl_weight_rev == m->weight_revision && m->infl_verts == m->vert_count &&
        m->infl_rev == m->revision)
        return;
    uint32_t n = m->vert_count, total = 0;
    uint32_t* start = realloc(m->infl_start, sizeof *start * (n + 1));
    if (!start) return;
    m->infl_start = start;
    for (uint32_t v = 0; v < n; v++) {
        start[v] = total;
        for (int g = 0; g < m->vgroup_count; g++) total += m->vgroups[g].w[v] > 0.0f ? 1 : 0;
    }
    start[n] = total;
    uint16_t* grp = realloc(m->infl_group, sizeof *grp * (total ? total : 1));
    float* w = realloc(m->infl_w, sizeof *w * (total ? total : 1));
    if (grp) m->infl_group = grp;
    if (w) m->infl_w = w;
    if (!grp || !w) return;
    for (uint32_t v = 0, k = 0; v < n; v++)
        for (int g = 0; g < m->vgroup_count; g++) {
            float x = m->vgroups[g].w[v];
            if (!(x > 0.0f)) continue; // the count above: a NaN weight (a damaged file) is neither, it was written past the end
            grp[k] = (uint16_t)g;
            w[k++] = x;
        }
    m->infl_valid = true;
    m->infl_weight_rev = m->weight_revision;
    m->infl_verts = n;
    m->infl_rev = m->revision;
}

void mesh_add_face_uv(Mesh* m, const uint32_t* verts, const float (*uv)[2], uint32_t n) {
    if (n < 3) return;
    uint32_t lcap = m->loop_cap;
    m->loops = grow(m->loops, &lcap, m->loop_count + n, sizeof *m->loops);
    uint32_t lcap2 = m->loop_cap;
    m->uv = grow(m->uv, &lcap2, m->loop_count + n, sizeof *m->uv);
    uint32_t lcap3 = m->loop_cap;
    m->lflag = grow(m->lflag, &lcap3, m->loop_count + n, sizeof *m->lflag);
    m->loop_cap = lcap;
    uint32_t cap = m->face_cap;
    m->face_start = grow(m->face_start, &cap, m->face_count + 1, sizeof *m->face_start);
    uint32_t cap2 = m->face_cap;
    m->face_size = grow(m->face_size, &cap2, m->face_count + 1, sizeof *m->face_size);
    uint32_t cap3 = m->face_cap;
    m->face_mat = grow(m->face_mat, &cap3, m->face_count + 1, sizeof *m->face_mat);
    uint32_t cap4 = m->face_cap;
    m->face_pick = grow(m->face_pick, &cap4, m->face_count + 1, sizeof *m->face_pick);
    if (!m->fflag && m->face_cap) m->fflag = calloc(m->face_cap, 1); // a reader that set the arrays itself
    uint32_t cap5 = m->face_cap;
    m->fflag = grow(m->fflag, &cap5, m->face_count + 1, sizeof *m->fflag);
    m->face_cap = cap;
    m->face_start[m->face_count] = m->loop_count;
    m->face_size[m->face_count] = n;
    m->face_mat[m->face_count] = 0;
    m->face_pick[m->face_count] = 0;
    m->fflag[m->face_count] = 0;
    memcpy(m->loops + m->loop_count, verts, sizeof *verts * n);
    if (uv) memcpy(m->uv + m->loop_count, uv, sizeof *uv * n);
    else memset(m->uv + m->loop_count, 0, sizeof *m->uv * n);
    memset(m->lflag + m->loop_count, 0, sizeof *m->lflag * n);
    m->loop_count += n;
    m->face_count++;
    if (m->sd) sculpt_data_face_added(m); // face sets, hidden faces
    if (m->attrs) mesh_attrs_face_added(m, n);
}

void mesh_add_face(Mesh* m, const uint32_t* verts, uint32_t n) { mesh_add_face_uv(m, verts, NULL, n); }

void mesh_add_loose_edge(Mesh* m, uint32_t a, uint32_t b) {
    if (a == b || a >= m->vert_count || b >= m->vert_count) return;
    m->loose = grow(m->loose, &m->loose_cap, m->loose_count + 1, sizeof *m->loose);
    m->loose[m->loose_count][0] = a < b ? a : b;
    m->loose[m->loose_count][1] = a < b ? b : a;
    m->loose_count++;
    m->gpu_dirty = true;
}

bool mesh_append(Mesh* m, const Mesh* src, mat4 xf, uint16_t mat_slot) {
    uint32_t base = m->vert_count, fmax = 3;
    for (uint32_t f = 0; f < src->face_count; f++) fmax = src->face_size[f] > fmax ? src->face_size[f] : fmax;
    uint32_t* verts = malloc(sizeof *verts * fmax);
    if (!verts) return false;
    mesh_select_all(m, false);
    for (uint32_t v = 0; v < src->vert_count; v++) {
        uint32_t i = mesh_add_vert(m, mat4_mul_point(xf, src->co[v]));
        m->vsel[i] = true; // the new geometry is the selection, as in Blender
    }
    for (uint32_t f = 0; f < src->face_count; f++) {
        uint32_t s = src->face_start[f], n = src->face_size[f];
        for (uint32_t k = 0; k < n; k++) verts[k] = base + src->loops[s + k];
        mesh_add_face_uv(m, verts, src->uv ? (const float(*)[2])(src->uv + s) : NULL, n);
        m->face_mat[m->face_count - 1] = mat_slot;
        m->fflag[m->face_count - 1] = src->fflag ? src->fflag[f] : 0;
    }
    free(verts);
    // vertex groups (by name; the ones m lacks are added) and shape keys (by name) of the source go along
    for (int g = 0; g < src->vgroup_count; g++) {
        int dg = mesh_vgroup_find(m, src->vgroups[g].name);
        if (dg < 0) dg = mesh_vgroup_add(m, src->vgroups[g].name);
        if (dg < 0) continue;
        for (uint32_t v = 0; v < src->vert_count; v++) m->vgroups[dg].w[base + v] = src->vgroups[g].w[v];
    }
    if (src->vgroup_count) mesh_weights_changed(m);
    if (src->sk) shapekeys_append(m, src, base, xf);
    mesh_rebuild(m);
    m->overlay_dirty = true;
    return true;
}

bool mesh_extract_selected(const Mesh* m, Mesh* out) {
    mesh_reset(out);
    uint32_t* remap = malloc(sizeof *remap * (m->vert_count ? m->vert_count : 1));
    if (!remap) return false;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) remap[v] = m->vsel[v] ? n++ : UINT32_MAX;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) mesh_add_vert(out, m->co[v]);
    uint32_t fmax = 3;
    for (uint32_t f = 0; f < m->face_count; f++) fmax = m->face_size[f] > fmax ? m->face_size[f] : fmax;
    uint32_t* verts = malloc(sizeof *verts * fmax);
    if (!verts) {
        free(remap);
        return false;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!mesh_face_selected(m, f)) continue;
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) verts[i] = remap[m->loops[s + i]];
        mesh_add_face_uv(out, verts, (const float(*)[2])(m->uv + s), k);
        out->face_mat[out->face_count - 1] = m->face_mat[f];
        out->fflag[out->face_count - 1] = m->fflag ? m->fflag[f] : 0;
    }
    for (uint32_t e = 0; e < m->loose_count; e++)
        if (m->vsel[m->loose[e][0]] && m->vsel[m->loose[e][1]]) mesh_add_loose_edge(out, remap[m->loose[e][0]], remap[m->loose[e][1]]);
    for (int g = 0; g < m->vgroup_count; g++) {
        int dg = mesh_vgroup_add(out, m->vgroups[g].name);
        if (dg < 0) continue;
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (remap[v] != UINT32_MAX) out->vgroups[dg].w[remap[v]] = m->vgroups[g].w[v];
    }
    bool ok = !m->sk || shapekeys_extract(m, out, remap);
    free(remap);
    free(verts);
    mesh_rebuild(out);
    return ok;
}

// A copy of n elements (NULL for none); aborts without memory, like grow().
static void* dup_array(const void* src, size_t n, size_t elem, bool zero_if_missing) {
    if (n == 0 || (!src && !zero_if_missing)) return NULL;
    void* p = src ? malloc(n * elem) : calloc(n, elem);
    if (!p) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    if (src) memcpy(p, src, n * elem);
    return p;
}

void mesh_copy(Mesh* dst, const Mesh* src) {
    // The arrays copied whole, the derived ones too (the same faces give the same edges and triangles); the render
    // vertices and bounds are then refreshed from the positions, so a source moved without mesh_update_positions
    // still copies right.
    mesh_reset(dst);
    dst->refcount = src->refcount;
    uint32_t nv = src->vert_count, nl = src->loop_count, nf = src->face_count;
    dst->co = dup_array(src->co, nv, sizeof *src->co, true);
    dst->vsel = dup_array(src->vsel, nv, sizeof *src->vsel, true);
    dst->vert_count = dst->vert_cap = nv;
    dst->loops = dup_array(src->loops, nl, sizeof *src->loops, true);
    dst->uv = dup_array(src->uv, nl, sizeof *src->uv, true);
    dst->lflag = dup_array(src->lflag, nl, sizeof *src->lflag, true);
    dst->loop_count = dst->loop_cap = nl;
    dst->face_start = dup_array(src->face_start, nf, sizeof *src->face_start, true);
    dst->face_size = dup_array(src->face_size, nf, sizeof *src->face_size, true);
    dst->face_mat = dup_array(src->face_mat, nf, sizeof *src->face_mat, true);
    dst->face_pick = dup_array(src->face_pick, nf, sizeof *src->face_pick, true);
    dst->fflag = dup_array(src->fflag, nf, sizeof *src->fflag, true);
    dst->auto_smooth = src->auto_smooth;
    dst->auto_smooth_angle = src->auto_smooth_angle;
    dst->wn = src->wn;
    dst->no_uv = src->no_uv;
    memcpy(dst->uv_name, src->uv_name, sizeof dst->uv_name);
    dst->shade_revision = src->shade_revision;
    dst->face_count = dst->face_cap = nf;
    dst->loose = dup_array(src->loose, src->loose_count, sizeof *src->loose, false);
    dst->loose_count = dst->loose_cap = dst->loose ? src->loose_count : 0;
    if (src->pick_name_count) {
        dst->pick_names = malloc(sizeof *dst->pick_names * (size_t)src->pick_name_count);
        if (dst->pick_names) {
            memcpy(dst->pick_names, src->pick_names, sizeof *dst->pick_names * (size_t)src->pick_name_count);
            dst->pick_name_count = src->pick_name_count;
        } else {
            if (dst->face_pick) memset(dst->face_pick, 0, sizeof *dst->face_pick * dst->face_count);
        }
    }
    dst->pick_revision = src->pick_revision;
    dst->uv_revision = src->uv_revision;
    for (int g = 0; g < src->vgroup_count; g++) {
        int dg = mesh_vgroup_add(dst, src->vgroups[g].name);
        if (dg >= 0 && src->vert_count) memcpy(dst->vgroups[dg].w, src->vgroups[g].w, sizeof(float) * src->vert_count);
    }
    dst->vgroup_active = src->vgroup_active;
    dst->sd = sculpt_data_copy(src->sd, nv, nf);
    dst->attrs = mesh_attrs_copy(src->attrs);
    dst->skl = skin_copy(src->skl);
    if (!shapekeys_copy(&dst->sk, src->sk)) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    dst->edges = dup_array(src->edges, src->edge_count, sizeof *src->edges, false);
    dst->eflag = dup_array(src->eflag, src->edge_count, sizeof *src->eflag, true);
    dst->ecrease = dup_array(src->ecrease, src->ecrease ? src->edge_count : 0, sizeof *src->ecrease, false);
    dst->ebweight = dup_array(src->ebweight, src->ebweight ? src->edge_count : 0, sizeof *src->ebweight, false);
    dst->edge_count = dst->edge_cap = src->edge_count;
    dst->rverts = dup_array(src->rverts, src->rvert_count, sizeof *src->rverts, false);
    dst->rvert_count = dst->rvert_cap = src->rvert_count;
    dst->rindices = dup_array(src->rindices, src->rindex_count, sizeof *src->rindices, false);
    dst->rindex_count = dst->rindex_cap = src->rindex_count;
    dst->tri_face = dup_array(src->tri_face, src->tri_count, sizeof *src->tri_face, false);
    dst->tri_count = dst->tri_cap = src->tri_count;
    dst->normals_domain = src->normals_domain;
    dst->corner_fan = dup_array(src->corner_fan, src->corner_fan ? nl : 0, sizeof *src->corner_fan, false);
    dst->corner_face = dup_array(src->corner_face, src->corner_face ? nl : 0, sizeof *src->corner_face, false);
    dst->fan_start = dup_array(src->fan_start, src->fan_start ? src->fan_count + 1 : 0, sizeof *src->fan_start, false);
    dst->fan_corners = dup_array(src->fan_corners, src->fan_start ? src->fan_start[src->fan_count] : 0, sizeof *src->fan_corners, false);
    dst->fan_count = src->fan_start ? src->fan_count : 0;
    dst->fan_pairs = dup_array(src->fan_pairs, src->fan_pair_count, sizeof *src->fan_pairs, false);
    dst->fan_pair_count = dst->fan_pairs ? src->fan_pair_count : 0;
    if (src->rvert_count != nl || (nf && !src->edges)) { // the source was never rebuilt
        mesh_rebuild(dst);
    } else {
        mesh_update_positions(dst);
        dst->revision = 1; // as the rebuild of a reset mesh leaves it
    }
    dst->topo_stamp = mesh_new_topo_stamp();
    dst->gpu_dirty = true;
    dst->gpu_moved_only = false;
    dst->overlay_dirty = true;
}

// mesh_update_positions in chunks of faces (render vertices) and of vertices (bounds); meshes from 4096 elements over
// the pool (chunks of 2048: a subdivided body of 15 k faces used 2 of 16 cores with chunks of 8192).
#define POSITIONS_CHUNK 2048
#define POSITIONS_PARALLEL 4096

typedef struct PositionsJob {
    Mesh* m;
    uint32_t* base;       // first render vertex of each face chunk
    vec3 (*bounds)[2];    // per vertex chunk
    vec3* fn;             // smooth shading: the face normals (written by positions_faces), NULL
    vec3* fan_n;          // and the normal of each fan
    vec3* contrib;        // large meshes: each smooth corner's share of its fan's normal (positions_contrib)
} PositionsJob;

static void positions_faces(void* arg, int c) {
    PositionsJob* j = arg;
    Mesh* m = j->m;
    uint32_t base = j->base[c], f1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
    if (f1 > m->face_count) f1 = m->face_count;
    for (uint32_t f = (uint32_t)c * POSITIONS_CHUNK; f < f1 && base < m->rvert_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 nrm = mesh_face_normal(m, f);
        if (j->fn) j->fn[f] = nrm;
        for (uint32_t i = 0; i < n && base < m->rvert_count; i++) {
            vec3 p = m->co[m->loops[s + i]];
            MeshVertex v = { { p.x, p.y, p.z }, { nrm.x, nrm.y, nrm.z } };
            m->rverts[base++] = v;
        }
    }
}

// Face normals only (the render vertices already have their positions).
static void positions_face_normals(void* arg, int c) {
    PositionsJob* j = arg;
    uint32_t f1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
    if (f1 > j->m->face_count) f1 = j->m->face_count;
    for (uint32_t f = (uint32_t)c * POSITIONS_CHUNK; f < f1; f++) j->fn[f] = mesh_face_normal(j->m, f);
}

// Each fan's normal: its faces' normals weighted by the corner angles (Blender's vertex and corner normals).
static void positions_fans(void* arg, int c) {
    PositionsJob* j = arg;
    const Mesh* m = j->m;
    uint32_t k1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
    if (k1 > m->fan_count) k1 = m->fan_count;
    for (uint32_t k = (uint32_t)c * POSITIONS_CHUNK; k < k1; k++) {
        vec3 sum = v3(0, 0, 0);
        for (uint32_t i = m->fan_start[k]; i < m->fan_start[k + 1]; i++) {
            uint32_t l = m->fan_corners[i], f = m->corner_face[l], s = m->face_start[f], n = m->face_size[f];
            uint32_t at = l - s;
            vec3 p = m->co[m->loops[l]];
            vec3 e1 = v3_norm(v3_sub(m->co[m->loops[s + (at + n - 1) % n]], p));
            vec3 e2 = v3_norm(v3_sub(m->co[m->loops[s + (at + 1) % n]], p));
            float w = mesh_acos_approx(v3_dot(e1, e2));
            sum = v3_add(sum, v3_scale(j->fn[f], w));
        }
        j->fan_n[k] = v3_norm(sum);
    }
}

// Large meshes: each smooth corner's share of its fan's normal first (its face's normal weighted by the corner angle,
// as positions_fans computes it), in face order; then each fan adds up its corners' shares. The same sums in the same
// order, with one scattered read per corner instead of about seven (meshes whose vertices are spread in memory, like
// scans, spent most of mesh_update_positions there). Every mesh since 22/11/2026 (was from 1 M corners): with each
// edge normalized once per face it is the cheaper way for any size (a character's normals 6.6 -> 4.3 ms a frame).
#define POSITIONS_CONTRIB 0u

static void positions_contrib(void* arg, int c) {
    PositionsJob* j = arg;
    const Mesh* m = j->m;
    uint32_t f1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
    if (f1 > m->face_count) f1 = m->face_count;
    for (uint32_t f = (uint32_t)c * POSITIONS_CHUNK; f < f1; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 fnrm = j->fn[f];
        if (n <= 16) {
            // Each edge normalized once (half the square roots): a corner's way back to the previous corner is exactly
            // the opposite of the previous corner's way forward (negating a difference and its scale is exact), so
            // dot(e1, e2) = -dot(u[at - 1], u[at]) bit for bit
            vec3 u[16];
            vec3 p0 = m->co[m->loops[s]], p = p0;
            for (uint32_t i = 0; i < n; i++) {
                vec3 q = i + 1 < n ? m->co[m->loops[s + i + 1]] : p0;
                u[i] = v3_norm(v3_sub(q, p));
                p = q;
            }
            for (uint32_t at = 0; at < n; at++) {
                uint32_t l = s + at;
                if (m->corner_fan[l] == UINT32_MAX) continue;
                vec3 a = u[at ? at - 1 : n - 1];
                j->contrib[l] = v3_scale(fnrm, mesh_acos_approx(-v3_dot(a, u[at])));
            }
            continue;
        }
        for (uint32_t at = 0; at < n; at++) {
            uint32_t l = s + at;
            if (m->corner_fan[l] == UINT32_MAX) continue;
            vec3 p = m->co[m->loops[l]];
            vec3 e1 = v3_norm(v3_sub(m->co[m->loops[s + (at + n - 1) % n]], p));
            vec3 e2 = v3_norm(v3_sub(m->co[m->loops[s + (at + 1) % n]], p));
            j->contrib[l] = v3_scale(fnrm, mesh_acos_approx(v3_dot(e1, e2)));
        }
    }
}

static void positions_fans_sum(void* arg, int c) {
    PositionsJob* j = arg;
    const Mesh* m = j->m;
    uint32_t k1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
    if (k1 > m->fan_count) k1 = m->fan_count;
    for (uint32_t k = (uint32_t)c * POSITIONS_CHUNK; k < k1; k++) {
        vec3 sum = v3(0, 0, 0);
        for (uint32_t i = m->fan_start[k]; i < m->fan_start[k + 1]; i++) sum = v3_add(sum, j->contrib[m->fan_corners[i]]);
        j->fan_n[k] = v3_norm(sum);
    }
}

// The smooth corners take their fan's normal (a fan without a direction keeps the face's).
static void positions_corners(void* arg, int c) {
    PositionsJob* j = arg;
    Mesh* m = j->m;
    uint32_t base = j->base[c], f1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
    if (f1 > m->face_count) f1 = m->face_count;
    for (uint32_t f = (uint32_t)c * POSITIONS_CHUNK; f < f1 && base < m->rvert_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n && base < m->rvert_count; i++, base++) {
            uint32_t fan = m->corner_fan[s + i];
            if (fan == UINT32_MAX) continue;
            vec3 nn = j->fan_n[fan];
            if (nn.x == 0.0f && nn.y == 0.0f && nn.z == 0.0f) continue;
            m->rverts[base].nrm[0] = nn.x;
            m->rverts[base].nrm[1] = nn.y;
            m->rverts[base].nrm[2] = nn.z;
        }
    }
}

static void positions_bounds(void* arg, int c) {
    PositionsJob* j = arg;
    const Mesh* m = j->m;
    uint32_t v0 = (uint32_t)c * POSITIONS_CHUNK, v1 = v0 + POSITIONS_CHUNK < m->vert_count ? v0 + POSITIONS_CHUNK : m->vert_count;
    vec3 lo = m->co[v0], hi = lo;
    for (uint32_t i = v0 + 1; i < v1; i++) {
        vec3 p = m->co[i]; // plain comparisons: fminf / fmaxf are calls with MSVC
        lo.x = p.x < lo.x ? p.x : lo.x, lo.y = p.y < lo.y ? p.y : lo.y, lo.z = p.z < lo.z ? p.z : lo.z;
        hi.x = p.x > hi.x ? p.x : hi.x, hi.y = p.y > hi.y ? p.y : hi.y, hi.z = p.z > hi.z ? p.z : hi.z;
    }
    j->bounds[c][0] = lo;
    j->bounds[c][1] = hi;
}

// ---------------------------------------------------------------------------
// Smooth shading: corner fans
// ---------------------------------------------------------------------------

static void fans_free(Mesh* m) {
    free(m->corner_fan);
    free(m->corner_face);
    free(m->fan_start);
    free(m->fan_corners);
    free(m->fan_pairs);
    m->corner_fan = m->corner_face = m->fan_start = m->fan_corners = NULL;
    m->fan_pairs = NULL;
    m->fan_count = m->fan_pair_count = 0;
}

// malloc for the fans; aborts without memory, like grow().
static void* fan_alloc(size_t n, size_t elem) {
    void* p = malloc((n ? n : 1) * elem);
    if (!p) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    return p;
}

static inline uint32_t corner_next(const Mesh* m, uint32_t l) {
    uint32_t f = m->corner_face[l];
    return l + 1 < m->face_start[f] + m->face_size[f] ? l + 1 : m->face_start[f];
}

// The fans' CSR from corner_fan (fan_count set).
static void fans_csr(Mesh* m) {
    uint32_t L = m->loop_count;
    m->fan_start = fan_alloc((size_t)m->fan_count + 1, sizeof *m->fan_start);
    memset(m->fan_start, 0, sizeof *m->fan_start * ((size_t)m->fan_count + 1));
    for (uint32_t l = 0; l < L; l++)
        if (m->corner_fan[l] != UINT32_MAX) m->fan_start[m->corner_fan[l] + 1]++;
    for (uint32_t k = 0; k < m->fan_count; k++) m->fan_start[k + 1] += m->fan_start[k];
    m->fan_corners = fan_alloc(m->fan_start[m->fan_count], sizeof *m->fan_corners);
    uint32_t* at = fan_alloc(m->fan_count, sizeof *at);
    memcpy(at, m->fan_start, sizeof *at * m->fan_count);
    for (uint32_t l = 0; l < L; l++)
        if (m->corner_fan[l] != UINT32_MAX) m->fan_corners[at[m->corner_fan[l]]++] = l;
    free(at);
}

static uint32_t uf_find(uint32_t* parent, uint32_t x) {
    while (parent[x] != x) {
        parent[x] = parent[parent[x]];
        x = parent[x];
    }
    return x;
}

static void uf_union(uint32_t* parent, uint32_t a, uint32_t b) {
    a = uf_find(parent, a);
    b = uf_find(parent, b);
    if (a != b) parent[a < b ? b : a] = a < b ? a : b; // the smallest corner is the root
}

// Corner domain: the smooth corners joined across the pair edges (auto smooth: only between faces at most
// auto_smooth_angle apart, by the face normals fn).
static void fans_group(Mesh* m, const vec3* fn) {
    uint32_t L = m->loop_count;
    free(m->fan_start);
    free(m->fan_corners);
    m->fan_start = m->fan_corners = NULL;
    if (!m->corner_fan) m->corner_fan = fan_alloc(L, sizeof *m->corner_fan);
    uint32_t* parent = m->corner_fan; // the union-find works in place
    for (uint32_t l = 0; l < L; l++) parent[l] = mesh_face_smooth(m, m->corner_face[l]) ? l : UINT32_MAX;
    float cos_lim = cosf(m->auto_smooth_angle);
    bool angle = m->auto_smooth && fn && m->auto_smooth_angle < TL_PI;
    for (uint32_t i = 0; i < m->fan_pair_count; i++) {
        uint32_t a = m->fan_pairs[i][0], b = m->fan_pairs[i][1];
        if (angle && v3_dot(fn[m->corner_face[a]], fn[m->corner_face[b]]) < cos_lim) continue; // sharp by angle
        uf_union(parent, a, corner_next(m, b));
        uf_union(parent, corner_next(m, a), b);
    }
    // Every corner straight to its root, then the roots numbered in loop order (a root is the smallest corner of its
    // fan, so it is numbered before the others read it)
    for (uint32_t l = 0; l < L; l++)
        if (parent[l] != UINT32_MAX) parent[l] = uf_find(parent, l);
    uint32_t count = 0;
    for (uint32_t l = 0; l < L; l++) {
        uint32_t p = parent[l];
        if (p == UINT32_MAX) continue;
        parent[l] = p == l ? (count++ | 0x80000000u) : parent[p];
    }
    for (uint32_t l = 0; l < L; l++)
        if (parent[l] != UINT32_MAX) parent[l] &= 0x7fffffffu;
    m->fan_count = count;
    fans_csr(m);
}

// The fans' topology after the faces, edges or shading flags change: the normals domain, the face of each corner,
// the vertex fans (all smooth, no sharp edge) or the edges that may join corners (mixed), grouped unless auto smooth
// needs the face normals.
static void fans_topology(Mesh* m) {
    fans_free(m);
    uint32_t L = m->loop_count, F = m->face_count, smooth = mesh_smooth_face_count(m);
    bool sharp = false;
    for (uint32_t e = 0; m->eflag && e < m->edge_count && !sharp; e++) sharp = (m->eflag[e] & MESH_EDGE_SHARP) != 0;
    if (!smooth || !L) {
        m->normals_domain = MESH_NORMALS_FACE;
        return;
    }
    m->corner_face = fan_alloc(L, sizeof *m->corner_face);
    for (uint32_t f = 0; f < F; f++)
        for (uint32_t i = 0; i < m->face_size[f]; i++) m->corner_face[m->face_start[f] + i] = f;
    if (smooth == F && !sharp && !m->auto_smooth) { // Blender's point domain: the vertex normals
        m->normals_domain = MESH_NORMALS_POINT;
        m->corner_fan = fan_alloc(L, sizeof *m->corner_fan);
        memcpy(m->corner_fan, m->loops, sizeof *m->corner_fan * L);
        m->fan_count = m->vert_count;
        fans_csr(m);
        return;
    }
    m->normals_domain = MESH_NORMALS_CORNER;
    // The first two corners using each edge; an edge joins fans when exactly two smooth faces use it in opposite
    // directions and it is not sharp (Blender: non-manifold edges and flipped neighbors are sharp too).
    uint32_t E = m->edge_count;
    uint32_t* first = fan_alloc(E, sizeof *first);
    uint32_t* second = fan_alloc(E, sizeof *second);
    uint8_t* uses = calloc(E ? E : 1, 1);
    if (!uses) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    EdgeMap em;
    em_init(&em, E + 1);
    for (uint32_t e = 0; e < E; e++) {
        bool added;
        em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
    }
    for (uint32_t l = 0; l < L; l++) {
        uint32_t e = em_get(&em, m->loops[l], m->loops[corner_next(m, l)]);
        if (e == UINT32_MAX) continue;
        if (uses[e] == 0) first[e] = l;
        else if (uses[e] == 1) second[e] = l;
        if (uses[e] < 3) uses[e]++;
    }
    em_free(&em);
    m->fan_pairs = fan_alloc(E, sizeof *m->fan_pairs);
    for (uint32_t e = 0; e < E; e++) {
        if (uses[e] != 2 || (m->eflag && (m->eflag[e] & MESH_EDGE_SHARP))) continue;
        uint32_t a = first[e], b = second[e];
        if (!mesh_face_smooth(m, m->corner_face[a]) || !mesh_face_smooth(m, m->corner_face[b])) continue;
        if (m->loops[a] != m->loops[corner_next(m, b)]) continue; // same direction: a flipped neighbor
        m->fan_pairs[m->fan_pair_count][0] = a;
        m->fan_pairs[m->fan_pair_count++][1] = b;
    }
    free(first);
    free(second);
    free(uses);
    if (!m->auto_smooth) fans_group(m, NULL);
}

// Smooth normals into the render vertices, whose positions and face normals are already written (fn: the face
// normals positions_faces kept, NULL to compute them).
static void fans_apply(Mesh* m, uint32_t* base, int fchunks, vec3* fn, bool par) {
    if (m->normals_domain == MESH_NORMALS_FACE || !m->corner_face) return;
    PositionsJob job = { m, base, NULL, fn, NULL };
    if (!fn) {
        job.fn = fan_alloc(m->face_count, sizeof *job.fn);
        if (par) tl_parallel_for(fchunks, positions_face_normals, &job);
        else for (int c = 0; c < fchunks; c++) positions_face_normals(&job, c);
    }
    if (m->auto_smooth && m->normals_domain == MESH_NORMALS_CORNER) fans_group(m, job.fn); // the angles moved
    if (m->fan_start && m->fan_count) {
        job.fan_n = fan_alloc(m->fan_count, sizeof *job.fan_n);
        int kchunks = (int)((m->fan_count + POSITIONS_CHUNK - 1) / POSITIONS_CHUNK);
        job.contrib = m->loop_count >= POSITIONS_CONTRIB ? malloc(sizeof *job.contrib * m->loop_count) : NULL;
        if (job.contrib) { // every mesh now (the same sums; each corner's share in face order, each edge normalized once)
            if (par) tl_parallel_for(fchunks, positions_contrib, &job);
            else for (int c = 0; c < fchunks; c++) positions_contrib(&job, c);
            if (par) tl_parallel_for(kchunks, positions_fans_sum, &job);
            else for (int c = 0; c < kchunks; c++) positions_fans_sum(&job, c);
            free(job.contrib);
        } else if (par) {
            tl_parallel_for(kchunks, positions_fans, &job);
        } else {
            for (int c = 0; c < kchunks; c++) positions_fans(&job, c);
        }
        if (par) tl_parallel_for(fchunks, positions_corners, &job);
        else for (int c = 0; c < fchunks; c++) positions_corners(&job, c);
        free(job.fan_n);
    }
    if (!fn) free(job.fn);
}

// First render vertex of each face chunk (in buf when there are at most 64 chunks).
static uint32_t* face_chunk_bases(const Mesh* m, int fchunks, uint32_t* buf) {
    uint32_t* base = fchunks <= 64 ? buf : malloc(sizeof *base * (size_t)fchunks);
    if (!base) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    for (int c = 0, b = 0; c < fchunks; c++) {
        base[c] = (uint32_t)b;
        uint32_t f1 = (uint32_t)(c + 1) * POSITIONS_CHUNK;
        for (uint32_t f = (uint32_t)c * POSITIONS_CHUNK; f < f1 && f < m->face_count; f++) b += (int)m->face_size[f];
    }
    return base;
}

// After mesh_rebuild's render vertices: the fans and the smooth normals.
static void rebuild_shading(Mesh* m) {
    fans_topology(m);
    if (m->normals_domain == MESH_NORMALS_FACE) {
        mesh_wnormal_apply(m, NULL);
        mesh_custom_normals_apply(m, NULL);
        return;
    }
    int fchunks = (int)((m->face_count + POSITIONS_CHUNK - 1) / POSITIONS_CHUNK);
    uint32_t buf[64];
    uint32_t* base = face_chunk_bases(m, fchunks, buf);
    fans_apply(m, base, fchunks, NULL, m->face_count + m->vert_count > POSITIONS_PARALLEL);
    mesh_wnormal_apply(m, NULL);
    mesh_custom_normals_apply(m, NULL);
    if (base != buf) free(base);
}

void mesh_update_positions(Mesh* m) {
    m->revision++;
    // mesh_rebuild's render vertices: the corners of every face, in face order
    int fchunks = (int)((m->face_count + POSITIONS_CHUNK - 1) / POSITIONS_CHUNK);
    int vchunks = (int)((m->vert_count + POSITIONS_CHUNK - 1) / POSITIONS_CHUNK);
    uint32_t base_buf[64];
    vec3 bounds_buf[64][2];
    uint32_t* base = face_chunk_bases(m, fchunks, base_buf);
    vec3 (*bounds)[2] = vchunks <= 64 ? bounds_buf : malloc(sizeof *bounds * (size_t)vchunks);
    if (!bounds) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    bool smooth = m->normals_domain != MESH_NORMALS_FACE && m->corner_face;
    PositionsJob job = { m, base, bounds, smooth || m->wn.on ? fan_alloc(m->face_count, sizeof(vec3)) : NULL, NULL };
    bool par = m->face_count + m->vert_count > POSITIONS_PARALLEL;
    if (par) tl_parallel_for(fchunks, positions_faces, &job);
    else for (int c = 0; c < fchunks; c++) positions_faces(&job, c);
    if (par) tl_parallel_for(vchunks, positions_bounds, &job);
    else for (int c = 0; c < vchunks; c++) positions_bounds(&job, c);
    if (smooth) fans_apply(m, base, fchunks, job.fn, par);
    if (job.fn) {
        mesh_wnormal_apply(m, job.fn);
        mesh_custom_normals_apply(m, job.fn);
        free(job.fn);
    } else {
        mesh_custom_normals_apply(m, NULL);
    }
    if (m->vert_count == 0) {
        m->bmin = m->bmax = v3(0, 0, 0);
    } else {
        m->bmin = bounds[0][0];
        m->bmax = bounds[0][1];
        for (int c = 1; c < vchunks; c++) {
            m->bmin = v3_min(m->bmin, bounds[c][0]);
            m->bmax = v3_max(m->bmax, bounds[c][1]);
        }
    }
    if (base != base_buf) free(base);
    if (bounds != bounds_buf) free(bounds);
    if (!m->gpu_dirty) m->gpu_moved_only = true; // a rebuild still waiting keeps its full upload
    m->gpu_dirty = true;
    mesh_dirty_clear(m); // the whole vertex buffer goes up
}

// ---------------------------------------------------------------------------
// Smooth shading: editing
// ---------------------------------------------------------------------------

static void ensure_fflag(Mesh* m) {
    if (m->fflag || !m->face_cap) return;
    m->fflag = calloc(m->face_cap, 1);
    if (!m->fflag) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
}

void mesh_shading_changed(Mesh* m) {
    m->shade_revision++;
    fans_topology(m);
    mesh_update_positions(m);
}

void mesh_set_smooth(Mesh* m, bool smooth) {
    ensure_fflag(m);
    for (uint32_t f = 0; f < m->face_count; f++)
        m->fflag[f] = (uint8_t)(smooth ? m->fflag[f] | MESH_FACE_SMOOTH : m->fflag[f] & ~MESH_FACE_SMOOTH);
    mesh_shading_changed(m);
}

uint32_t mesh_set_smooth_selected(Mesh* m, bool smooth) {
    ensure_fflag(m);
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!mesh_face_selected(m, f) || mesh_face_smooth(m, f) == smooth) continue;
        m->fflag[f] = (uint8_t)(smooth ? m->fflag[f] | MESH_FACE_SMOOTH : m->fflag[f] & ~MESH_FACE_SMOOTH);
        n++;
    }
    if (n) mesh_shading_changed(m);
    return n;
}

uint32_t mesh_smooth_face_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t f = 0; m->fflag && f < m->face_count; f++) n += m->fflag[f] & MESH_FACE_SMOOTH;
    return n;
}

uint32_t mesh_mark_sharp(Mesh* m, bool sharp) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!mesh_edge_selected(m, e) || mesh_edge_sharp(m, e) == sharp) continue;
        m->eflag[e] = (uint8_t)(sharp ? m->eflag[e] | MESH_EDGE_SHARP : m->eflag[e] & ~MESH_EDGE_SHARP);
        n++;
    }
    if (n) mesh_shading_changed(m);
    return n;
}

uint32_t mesh_sharp_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) n += mesh_edge_sharp(m, e) ? 1 : 0;
    return n;
}

void mesh_smooth_by_angle(Mesh* m, float angle, bool keep_sharp) {
    ensure_fflag(m);
    for (uint32_t f = 0; f < m->face_count; f++) m->fflag[f] |= MESH_FACE_SMOOTH;
    // Blender's Shade Smooth by Angle: the edges between two faces more than angle apart are sharp (an edge of one
    // face, or of more than two, has no angle and stays as it is)
    uint32_t E = m->edge_count;
    uint32_t* fa = fan_alloc(E, sizeof *fa);
    uint32_t* fb = fan_alloc(E, sizeof *fb);
    uint8_t* uses = calloc(E ? E : 1, 1);
    uint32_t* le = mesh_loop_edges(m);
    if (!uses || !le) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t i = 0; i < m->face_size[f]; i++) {
            uint32_t e = le[m->face_start[f] + i];
            if (e == UINT32_MAX) continue;
            if (uses[e] == 0) fa[e] = f;
            else if (uses[e] == 1) fb[e] = f;
            if (uses[e] < 3) uses[e]++;
        }
    float cos_lim = cosf(angle);
    for (uint32_t e = 0; e < E; e++) {
        if (uses[e] != 2) continue;
        if (v3_dot(mesh_face_normal(m, fa[e]), mesh_face_normal(m, fb[e])) < cos_lim) m->eflag[e] |= MESH_EDGE_SHARP;
        else if (!keep_sharp) m->eflag[e] &= (uint8_t)~MESH_EDGE_SHARP;
    }
    free(fa);
    free(fb);
    free(uses);
    free(le);
    mesh_shading_changed(m);
}

void mesh_set_auto_smooth(Mesh* m, bool on, float angle) {
    m->auto_smooth = on;
    m->auto_smooth_angle = angle;
    if (on) { // Blender's Shade Auto Smooth also makes every face smooth
        ensure_fflag(m);
        for (uint32_t f = 0; f < m->face_count; f++) m->fflag[f] |= MESH_FACE_SMOOTH;
    }
    mesh_shading_changed(m);
}

MeshNormalsDomain mesh_normals_domain(const Mesh* m) { return (MeshNormalsDomain)m->normals_domain; }

void mesh_corner_normals(const Mesh* m, vec3* out) {
    for (uint32_t f = 0, base = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++, base++)
            out[s + i] = base < m->rvert_count ? v3(m->rverts[base].nrm[0], m->rverts[base].nrm[1], m->rverts[base].nrm[2])
                                               : mesh_face_normal(m, f);
    }
}

vec3 mesh_face_center(const Mesh* m, uint32_t f) {
    vec3 c = v3(0, 0, 0);
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++) c = v3_add(c, m->co[m->loops[s + i]]);
    return v3_scale(c, 1.0f / (float)n);
}

vec3 mesh_face_normal(const Mesh* m, uint32_t f) {
    vec3 nrm = v3(0, 0, 0);
    uint32_t s = m->face_start[f], n = m->face_size[f];
    if (!n) return nrm;
    const uint32_t* lp = m->loops + s;
    vec3 first = m->co[lp[0]], c = first;
    for (uint32_t i = 0; i < n; i++) { // Newell's method (each corner read once, no modulo: the same sums in the same order)
        vec3 d = i + 1 < n ? m->co[lp[i + 1]] : first;
        nrm.x += (c.y - d.y) * (c.z + d.z);
        nrm.y += (c.z - d.z) * (c.x + d.x);
        nrm.z += (c.x - d.x) * (c.y + d.y);
        c = d;
    }
    return v3_norm(nrm);
}

// mesh_rebuild of large meshes over the pool, with the same result as the serial code (edges in order of first use).
// Positions t of the corners in face order (the render vertices) are split in face chunks; each corner's edge goes to
// one of REBUILD_PARTS hash partitions, each partition finds the first corner of each edge, and the edges are numbered
// in corner order.
#define REBUILD_PARALLEL (1u << 18)
#define REBUILD_PARTS 256

typedef struct RebuildJob {
    Mesh* m;
    int chunks;
    uint32_t* base;     // [chunks + 1] first corner position of each face chunk
    uint32_t* tri_base; // [chunks] first triangle
    uint64_t* keys;     // per corner position: its edge (edge_key)
    uint32_t* offs;     // [chunks][REBUILD_PARTS] counts, then write positions
    uint32_t part_start[REBUILD_PARTS + 1];
    uint32_t* order;    // corner positions grouped by partition, then the edge of each corner position
    uint32_t* first;    // per corner position: the first one with the same edge
    uint32_t* ecount;   // [chunks] new edges in the chunk, then the first edge index
    volatile int32_t fail;
} RebuildJob;

static inline uint32_t rb_face0(int c) { return (uint32_t)c * POSITIONS_CHUNK; }
static inline uint32_t rb_part(uint64_t key) { return (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 56); }

static void rb_keys(void* arg, int c) {
    RebuildJob* j = arg;
    const Mesh* m = j->m;
    uint32_t t = j->base[c], f1 = rb_face0(c + 1) < m->face_count ? rb_face0(c + 1) : m->face_count;
    uint32_t* cnt = j->offs + (size_t)c * REBUILD_PARTS;
    for (uint32_t f = rb_face0(c); f < f1; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++, t++) {
            uint64_t k = edge_key(m->loops[s + i], m->loops[s + (i + 1) % n]);
            j->keys[t] = k;
            cnt[rb_part(k)]++;
        }
    }
}

static void rb_scatter(void* arg, int c) {
    RebuildJob* j = arg;
    uint32_t* pos = j->offs + (size_t)c * REBUILD_PARTS;
    for (uint32_t t = j->base[c]; t < j->base[c + 1]; t++) j->order[pos[rb_part(j->keys[t])]++] = t;
}

static void rb_partition(void* arg, int p) {
    RebuildJob* j = arg;
    uint32_t a = j->part_start[p], b = j->part_start[p + 1];
    if (a == b) return;
    uint32_t cap = 16;
    while (cap < (b - a) * 2) cap *= 2;
    uint32_t* table = malloc(sizeof *table * cap);
    if (!table) {
        tl_atomic_store(&j->fail, 1);
        return;
    }
    memset(table, 0xff, sizeof *table * cap);
    for (uint32_t k = a; k < b; k++) { // corner positions in increasing order: the first of each edge is kept
        uint32_t t = j->order[k];
        uint64_t key = j->keys[t];
        uint32_t s = (uint32_t)(key * 0xff51afd7ed558ccdull >> 32) & (cap - 1);
        while (table[s] != UINT32_MAX && j->keys[table[s]] != key) s = (s + 1) & (cap - 1);
        if (table[s] == UINT32_MAX) table[s] = t;
        j->first[t] = table[s];
    }
    free(table);
}

static void rb_count_new(void* arg, int c) {
    RebuildJob* j = arg;
    uint32_t n = 0;
    for (uint32_t t = j->base[c]; t < j->base[c + 1]; t++) n += j->first[t] == t;
    j->ecount[c] = n;
}

static void rb_number(void* arg, int c) {
    RebuildJob* j = arg;
    uint32_t e = j->ecount[c];
    for (uint32_t t = j->base[c]; t < j->base[c + 1]; t++) {
        if (j->first[t] != t) continue;
        uint64_t k = j->keys[t];
        j->m->edges[e][0] = (uint32_t)(k >> 32);
        j->m->edges[e][1] = (uint32_t)k;
        e++;
    }
}

// The n - 2 triangles of face f (corner indices + base) into out: a fan from the first corner when every fan triangle
// faces the way the face does (convex faces, most quads), else ear clipping (Blender's polyfill: concave faces, faces
// whose hole a boolean bridged), which a fan would cover twice.
void mesh_face_triangles(const Mesh* m, uint32_t f, uint32_t base, uint32_t* out) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    bool fan = n <= 3;
    if (!fan) {
        vec3 nrm = mesh_face_normal(m, f), p0 = m->co[m->loops[s]];
        fan = true;
        for (uint32_t i = 1; i + 1 < n && fan; i++) {
            vec3 a = v3_sub(m->co[m->loops[s + i]], p0), b = v3_sub(m->co[m->loops[s + i + 1]], p0);
            fan = v3_dot(v3_cross(a, b), nrm) > 0.0f;
        }
    }
    if (!fan) {
        vec3 small[64];
        vec3* pts = n <= 64 ? small : malloc(sizeof *pts * n);
        if (pts) {
            for (uint32_t i = 0; i < n; i++) pts[i] = m->co[m->loops[s + i]];
            uint32_t t = mod_polyfill(pts, n, out);
            if (pts != small) free(pts);
            if (t == n - 2) {
                for (uint32_t i = 0; i < 3 * t; i++) out[i] += base;
                return;
            }
        }
    }
    for (uint32_t i = 1; i + 1 < n; i++) {
        out[3 * (i - 1)] = base;
        out[3 * (i - 1) + 1] = base + i;
        out[3 * (i - 1) + 2] = base + i + 1;
    }
}

static void rb_triangles(void* arg, int c) {
    RebuildJob* j = arg;
    Mesh* m = j->m;
    uint32_t base = j->base[c], tri = j->tri_base[c];
    uint32_t f1 = rb_face0(c + 1) < m->face_count ? rb_face0(c + 1) : m->face_count;
    for (uint32_t f = rb_face0(c); f < f1; f++) {
        uint32_t n = m->face_size[f];
        if (n >= 3) mesh_face_triangles(m, f, base, m->rindices + 3 * tri);
        for (uint32_t i = 1; i + 1 < n; i++, tri++) m->tri_face[tri] = f;
        base += n;
    }
}

// Edges, render vertices, triangles and bounds of a large mesh; false (nothing changed but the edge count) without
// memory: the caller runs the serial code.
static bool rebuild_parallel(Mesh* m) {
    RebuildJob j;
    memset(&j, 0, sizeof j);
    j.m = m;
    j.chunks = (int)((m->face_count + POSITIONS_CHUNK - 1) / POSITIONS_CHUNK);
    uint32_t L = 0, T = 0;
    for (uint32_t f = 0; f < m->face_count; f++) L += m->face_size[f], T += m->face_size[f] - 2;
    j.base = malloc(sizeof *j.base * ((size_t)j.chunks + 1));
    j.tri_base = malloc(sizeof *j.tri_base * ((size_t)j.chunks + 1));
    j.ecount = malloc(sizeof *j.ecount * ((size_t)j.chunks + 1));
    j.offs = calloc((size_t)j.chunks * REBUILD_PARTS, sizeof *j.offs);
    j.keys = malloc(sizeof *j.keys * L);
    j.order = malloc(sizeof *j.order * L);
    j.first = malloc(sizeof *j.first * L);
    bool ok = j.base && j.tri_base && j.ecount && j.offs && j.keys && j.order && j.first;
    if (ok) {
        uint32_t t = 0, tri = 0;
        for (int c = 0; c < j.chunks; c++) {
            j.base[c] = t;
            j.tri_base[c] = tri;
            for (uint32_t f = rb_face0(c); f < rb_face0(c + 1) && f < m->face_count; f++) t += m->face_size[f], tri += m->face_size[f] - 2;
        }
        j.base[j.chunks] = t;
        tl_parallel_for(j.chunks, rb_keys, &j);
        task_pump(); // a busy import of a huge mesh keeps redrawing (tasks.h; nothing otherwise)
        uint32_t total = 0;
        for (int p = 0; p < REBUILD_PARTS; p++) {
            j.part_start[p] = total;
            for (int c = 0; c < j.chunks; c++) {
                uint32_t* x = &j.offs[(size_t)c * REBUILD_PARTS + p];
                uint32_t n = *x;
                *x = total;
                total += n;
            }
        }
        j.part_start[REBUILD_PARTS] = total;
        tl_parallel_for(j.chunks, rb_scatter, &j);
        task_pump(); // a busy import of a huge mesh keeps redrawing (tasks.h; nothing otherwise)
        tl_parallel_for(REBUILD_PARTS, rb_partition, &j);
        ok = !j.fail;
    }
    if (ok) {
        tl_parallel_for(j.chunks, rb_count_new, &j);
        task_pump(); // a busy import of a huge mesh keeps redrawing (tasks.h; nothing otherwise)
        uint32_t e = 0;
        for (int c = 0; c < j.chunks; c++) {
            uint32_t n = j.ecount[c];
            j.ecount[c] = e;
            e += n;
        }
        m->edges = grow(m->edges, &m->edge_cap, e ? e : 1, sizeof *m->edges);
        m->edge_count = e;
        tl_parallel_for(j.chunks, rb_number, &j);
        task_pump(); // a busy import of a huge mesh keeps redrawing (tasks.h; nothing otherwise)
        m->rverts = grow(m->rverts, &m->rvert_cap, L ? L : 1, sizeof *m->rverts);
        m->rindices = grow(m->rindices, &m->rindex_cap, 3 * T ? 3 * T : 1, sizeof *m->rindices);
        m->tri_face = grow(m->tri_face, &m->tri_cap, T ? T : 1, sizeof *m->tri_face);
        m->rvert_count = L;
        m->rindex_count = 3 * T;
        m->tri_count = T;
        tl_parallel_for(j.chunks, rb_triangles, &j);
        task_pump(); // a busy import of a huge mesh keeps redrawing (tasks.h; nothing otherwise)
    }
    free(j.tri_base);
    free(j.ecount);
    free(j.offs);
    free(j.keys);
    free(j.order);
    free(j.first);
    if (ok) { // render vertices and bounds: mesh_update_positions' jobs
        int vchunks = (int)((m->vert_count + POSITIONS_CHUNK - 1) / POSITIONS_CHUNK);
        vec3 (*bounds)[2] = malloc(sizeof *bounds * (size_t)(vchunks ? vchunks : 1));
        ok = bounds != NULL;
        if (ok) {
            PositionsJob pj = { m, j.base, bounds };
            tl_parallel_for(j.chunks, positions_faces, &pj);
            tl_parallel_for(vchunks, positions_bounds, &pj);
            task_pump(); // a busy import of a huge mesh keeps redrawing (tasks.h; nothing otherwise)
            m->bmin = m->bmax = v3(0, 0, 0);
            if (vchunks) {
                m->bmin = bounds[0][0];
                m->bmax = bounds[0][1];
                for (int c = 1; c < vchunks; c++) {
                    m->bmin = v3_min(m->bmin, bounds[c][0]);
                    m->bmax = v3_max(m->bmax, bounds[c][1]);
                }
            }
            free(bounds);
        }
    }
    free(j.base);
    return ok;
}

// Tests: false runs mesh_rebuild serially whatever the size.
bool g_mesh_rebuild_parallel = true;
uint32_t g_mesh_rebuild_count;

void mesh_rebuild(Mesh* m) {
    g_mesh_rebuild_count++;
    m->revision++;
    m->topo_stamp = mesh_new_topo_stamp();
    mesh_dirty_clear(m); // everything is uploaded again
    // Edge flags (seams), creases and bevel weights follow their vertex pairs into the new edge list: the map holds
    // the old edge of each flagged pair, its values are read from copies of the old arrays.
    EdgeMap keep = { 0 };
    uint32_t flagged = 0;
    uint8_t* old_flag = NULL;
    float *old_crease = NULL, *old_bw = NULL;
    for (uint32_t e = 0; e < m->edge_count; e++)
        flagged += (m->eflag && m->eflag[e]) || (m->ecrease && m->ecrease[e] != 0.0f) ||
                   (m->ebweight && m->ebweight[e] != 0.0f);
    if (flagged) {
        em_init(&keep, flagged);
        old_flag = m->eflag ? dup_array(m->eflag, m->edge_count, 1, false) : NULL;
        old_crease = m->ecrease ? dup_array(m->ecrease, m->edge_count, sizeof *old_crease, false) : NULL;
        old_bw = m->ebweight ? dup_array(m->ebweight, m->edge_count, sizeof *old_bw, false) : NULL;
        for (uint32_t e = 0; e < m->edge_count; e++) {
            bool added;
            if ((old_flag && old_flag[e]) || (old_crease && old_crease[e] != 0.0f) || (old_bw && old_bw[e] != 0.0f))
                em_get_or_add(&keep, m->edges[e][0], m->edges[e][1], e, &added);
        }
    }
#undef EDGE_KEPT
    bool had_crease = m->ecrease != NULL, had_bw = m->ebweight != NULL;
    bool parallel = g_mesh_rebuild_parallel && m->loop_count >= REBUILD_PARALLEL && tl_pool_threads() > 1 && rebuild_parallel(m);
    // Unique edges
    if (!parallel) m->edge_count = 0;
    EdgeMap em;
    em_init(&em, parallel ? 1 : m->loop_count + 1);
    for (uint32_t f = 0; !parallel && f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
            bool added;
            em_get_or_add(&em, a, b, m->edge_count, &added);
            if (added) {
                m->edges = grow(m->edges, &m->edge_cap, m->edge_count + 1, sizeof *m->edges);
                m->edges[m->edge_count][0] = a < b ? a : b;
                m->edges[m->edge_count][1] = a < b ? b : a;
                m->edge_count++;
            }
        }
    }
    em_free(&em);
    uint8_t* ef = realloc(m->eflag, m->edge_count ? m->edge_count : 1);
    if (!ef) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    m->eflag = ef;
    memset(ef, 0, m->edge_count);
    free(m->ecrease);
    free(m->ebweight);
    m->ecrease = old_crease ? calloc(m->edge_count ? m->edge_count : 1, sizeof *m->ecrease) : NULL;
    m->ebweight = old_bw ? calloc(m->edge_count ? m->edge_count : 1, sizeof *m->ebweight) : NULL;
    if (flagged) {
        for (uint32_t e = 0; e < m->edge_count; e++) {
            uint32_t o = em_get(&keep, m->edges[e][0], m->edges[e][1]);
            if (o == UINT32_MAX) continue;
            if (old_flag) ef[e] = old_flag[o];
            if (old_crease && m->ecrease) m->ecrease[e] = old_crease[o];
            if (old_bw && m->ebweight) m->ebweight[e] = old_bw[o];
        }
        em_free(&keep);
    }
    free(old_flag);
    free(old_crease);
    free(old_bw);

    // Flat-shaded triangles (mesh_face_triangles: a fan, or ear clipping for concave faces)
    if (!parallel) m->rvert_count = m->rindex_count = m->tri_count = 0;
    for (uint32_t f = 0; !parallel && f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 nrm = mesh_face_normal(m, f);
        uint32_t base = m->rvert_count;
        m->rverts = grow(m->rverts, &m->rvert_cap, m->rvert_count + n, sizeof *m->rverts);
        for (uint32_t i = 0; i < n; i++) {
            vec3 p = m->co[m->loops[s + i]];
            MeshVertex v = { { p.x, p.y, p.z }, { nrm.x, nrm.y, nrm.z } };
            m->rverts[m->rvert_count++] = v;
        }
        m->rindices = grow(m->rindices, &m->rindex_cap, m->rindex_count + (n - 2) * 3, sizeof *m->rindices);
        m->tri_face = grow(m->tri_face, &m->tri_cap, m->tri_count + (n - 2), sizeof *m->tri_face);
        if (n >= 3) {
            mesh_face_triangles(m, f, base, m->rindices + m->rindex_count);
            m->rindex_count += (n - 2) * 3;
        }
        for (uint32_t i = 1; i + 1 < n; i++) m->tri_face[m->tri_count++] = f;
    }

    if (parallel) {
        // done by rebuild_parallel
    } else if (m->vert_count == 0) {
        m->bmin = m->bmax = v3(0, 0, 0);
    } else {
        m->bmin = m->bmax = m->co[0];
        for (uint32_t i = 1; i < m->vert_count; i++) {
            m->bmin = v3_min(m->bmin, m->co[i]);
            m->bmax = v3_max(m->bmax, m->co[i]);
        }
    }
    rebuild_shading(m);
    m->gpu_dirty = true;
    m->gpu_moved_only = false;
    m->overlay_dirty = true;
}

// ---------------------------------------------------------------------------
// Selection
// ---------------------------------------------------------------------------

bool mesh_face_selected(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    const uint8_t* hidden = sculpt_hide(m); // a hidden face is never selected (Edit Mode's H, Sculpt's face sets)
    if (hidden && hidden[f]) return false;
    for (uint32_t i = 0; i < n; i++)
        if (!m->vsel[m->loops[s + i]]) return false;
    return true;
}

bool mesh_edge_verts(const Mesh* m, uint32_t e, uint32_t* a, uint32_t* b) {
    const uint32_t* v = e < m->edge_count                    ? m->edges[e]
                        : e - m->edge_count < m->loose_count ? m->loose[e - m->edge_count]
                                                             : NULL;
    if (!v) return false;
    *a = v[0];
    *b = v[1];
    return true;
}

bool mesh_edge_selected(const Mesh* m, uint32_t e) {
    uint32_t a, b;
    return mesh_edge_verts(m, e, &a, &b) && m->vsel[a] && m->vsel[b];
}

void mesh_select_all(Mesh* m, bool select) {
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = select;
    m->overlay_dirty = true;
}

void mesh_select_invert(Mesh* m) {
    for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = !m->vsel[i];
    m->overlay_dirty = true;
}

void mesh_select_face(Mesh* m, uint32_t f, bool select) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    for (uint32_t i = 0; i < n; i++) m->vsel[m->loops[s + i]] = select;
    m->overlay_dirty = true;
}

uint32_t mesh_assign_slot_selected(Mesh* m, int slot) {
    if (!m->face_mat || slot < 0) return 0;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (mesh_face_selected(m, f) && m->face_mat[f] != (uint16_t)slot) m->face_mat[f] = (uint16_t)slot, n++;
    if (n) mesh_rebuild(m); // the triangles carry their slot
    return n;
}

uint32_t mesh_select_slot(Mesh* m, int slot, bool select) {
    if (!m->face_mat || slot < 0) return 0;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_mat[f] == (uint16_t)slot) mesh_select_face(m, f, select), n++;
    return n;
}

uint32_t mesh_selected_vert_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) n += m->vsel[i] ? 1 : 0;
    return n;
}

uint32_t mesh_selected_edge_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) n += mesh_edge_selected(m, e) ? 1 : 0;
    return n;
}

uint32_t mesh_selected_face_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) n += mesh_face_selected(m, f) ? 1 : 0;
    return n;
}

// ---------------------------------------------------------------------------
// Topology edits
// ---------------------------------------------------------------------------

// Removes vertices no face uses and renumbers the loops.
static void mesh_compact(Mesh* m) {
    uint32_t old_count = m->vert_count;
    uint32_t* remap = malloc(sizeof *remap * (m->vert_count ? m->vert_count : 1));
    for (uint32_t i = 0; i < m->vert_count; i++) remap[i] = UINT32_MAX;
    for (uint32_t l = 0; l < m->loop_count; l++) remap[m->loops[l]] = 0;
    for (uint32_t e = 0; e < m->loose_count; e++) remap[m->loose[e][0]] = remap[m->loose[e][1]] = 0; // loose edges keep theirs
    uint32_t n = 0;
    for (uint32_t i = 0; i < m->vert_count; i++) {
        if (remap[i] == UINT32_MAX) continue;
        m->co[n] = m->co[i];
        m->vsel[n] = m->vsel[i];
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[n] = m->vgroups[g].w[i];
        remap[i] = n++;
    }
    if (m->vgroup_count && n != m->vert_count) mesh_weights_changed(m);
    m->vert_count = n;
    if (m->sk) shapekeys_remap(m, remap, old_count);
    if (m->sd) sculpt_data_remap_verts(m, remap, old_count, n);
    if (m->attrs) mesh_attrs_remap_verts(m, remap, old_count, n);
    for (uint32_t l = 0; l < m->loop_count; l++) m->loops[l] = remap[m->loops[l]];
    for (uint32_t e = 0; e < m->loose_count; e++)
        for (int k = 0; k < 2; k++) m->loose[e][k] = remap[m->loose[e][k]];
    // Edge flags are matched by vertex pair in mesh_rebuild: renumber the old edges too (gone ones lose theirs).
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t a = remap[m->edges[e][0]], b = remap[m->edges[e][1]];
        if (a == UINT32_MAX || b == UINT32_MAX) {
            if (m->eflag) m->eflag[e] = 0;
            if (m->ecrease) m->ecrease[e] = 0.0f;
            if (m->ebweight) m->ebweight[e] = 0.0f;
            continue;
        }
        m->edges[e][0] = a < b ? a : b;
        m->edges[e][1] = a < b ? b : a;
    }
    free(remap);
}

static void mesh_remove_faces(Mesh* m, const bool* remove);
void mesh_remove_faces_where(Mesh* m, const bool* remove) { mesh_remove_faces(m, remove); }

static void mesh_remove_faces(Mesh* m, const bool* remove) {
    uint32_t nf = 0, nl = 0, old = m->face_count, old_loops = m->loop_count;
    // the sculpt face data and the attributes (faces, corners) follow
    uint32_t* fremap = m->sd || m->attrs ? malloc(sizeof *fremap * (old ? old : 1)) : NULL;
    uint32_t* lremap = m->attrs ? malloc(sizeof *lremap * (old_loops ? old_loops : 1)) : NULL;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (fremap) fremap[f] = remove[f] ? UINT32_MAX : nf;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 0; lremap && k < n; k++) lremap[s + k] = remove[f] ? UINT32_MAX : nl + k;
        if (remove[f]) continue;
        memmove(m->loops + nl, m->loops + s, sizeof *m->loops * n);
        memmove(m->uv + nl, m->uv + s, sizeof *m->uv * n);
        memmove(m->lflag + nl, m->lflag + s, sizeof *m->lflag * n);
        m->face_start[nf] = nl;
        m->face_size[nf] = n;
        m->face_mat[nf] = m->face_mat[f];
        m->face_pick[nf] = m->face_pick[f];
        if (m->fflag) m->fflag[nf] = m->fflag[f];
        nl += n;
        nf++;
    }
    m->face_count = nf;
    m->loop_count = nl;
    if (fremap && m->sd) sculpt_data_remap_faces(m, fremap, old, nf);
    if (fremap && lremap) mesh_attrs_remap_faces(m, fremap, old, lremap, old_loops);
    free(fremap);
    free(lremap);
}

uint32_t mesh_delete(Mesh* m, SelectMode mode) {
    bool* remove = calloc(m->face_count ? m->face_count : 1, sizeof *remove);
    uint32_t removed = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        bool hit = false;
        if (mode == SELECT_FACE) {
            hit = mesh_face_selected(m, f);
        } else {
            for (uint32_t i = 0; i < n && !hit; i++) {
                uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % n];
                hit = mode == SELECT_VERTEX ? m->vsel[a] : (m->vsel[a] && m->vsel[b]);
            }
        }
        remove[f] = hit;
        removed += hit ? 1 : 0;
    }
    uint32_t nl = 0; // loose edges go with their selected vertices (both in Edge and Face mode)
    for (uint32_t e = 0; e < m->loose_count; e++) {
        bool sa = m->vsel[m->loose[e][0]], sb = m->vsel[m->loose[e][1]];
        if (mode == SELECT_VERTEX ? (sa || sb) : (sa && sb)) {
            removed++;
            continue;
        }
        m->loose[nl][0] = m->loose[e][0];
        m->loose[nl++][1] = m->loose[e][1];
    }
    m->loose_count = nl;
    mesh_remove_faces(m, remove);
    free(remove);
    mesh_compact(m);
    mesh_select_all(m, false);
    mesh_rebuild(m);
    return removed;
}

// Copy of vertex v (position, weights, shape keys), for extrusions.
uint32_t mesh_dup_vert(Mesh* m, uint32_t v) {
    uint32_t n = mesh_add_vert(m, m->co[v]);
    for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[n] = m->vgroups[g].w[v];
    if (m->vgroup_count) mesh_weights_changed(m);
    if (m->sk) shapekeys_vert_copy(m, n, v);
    if (m->attrs) mesh_attrs_vert_copy(m, n, v);
    return n;
}

uint32_t mesh_vert_interp(Mesh* m, const uint32_t* src, const float* w, int n) {
    vec3 p = v3(0, 0, 0);
    for (int i = 0; i < n; i++) p = v3_add(p, v3_scale(m->co[src[i]], w[i]));
    uint32_t v = mesh_add_vert(m, p);
    for (int g = 0; g < m->vgroup_count; g++) {
        float x = 0.0f;
        for (int i = 0; i < n; i++) x += m->vgroups[g].w[src[i]] * w[i];
        m->vgroups[g].w[v] = clampf(x, 0.0f, 1.0f);
    }
    if (m->vgroup_count) mesh_weights_changed(m);
    if (m->sk) shapekeys_vert_interp(m, v, src, w, n);
    if (m->attrs) mesh_attrs_vert_interp(m, v, src, w, n);
    return v;
}

void mesh_compact_verts(Mesh* m) { mesh_compact(m); }

// Blender's Extrude (E, mesh.extrude_context: edbm_extrude_mesh + bmo_extrude_face_region): what is extruded follows
// the select mode. Vertex mode: one vertex, or vertices with no edge between them, extrude one by one into loose
// edges (extrude_vert_indiv); otherwise the selected faces, edges and the vertices on no selected edge go together.
// Edge mode: the selected edges (and faces); face mode: the faces only. Faces are duplicated and their edges with
// fewer than two selected faces (and selected edges off them) become side quads; a lone vertex becomes a loose edge.
// The original faces go away unless every selected edge has only selected faces (a whole open sheet extrudes into a
// closed shell: the originals stay, flipped). Side quads take the face across their edge (material, shading, the UVs
// of the edge), as Blender's bm_extrude_copy_face_loop_attributes.
ExtrudeResult mesh_extrude_mode(Mesh* m, int mode, vec3* normal) {
    uint32_t nf = m->face_count, nv = m->vert_count, ne = m->edge_count, nl = m->loose_count;
    *normal = v3(0, 0, 0);
    uint32_t tot_v = 0;
    for (uint32_t v = 0; v < nv; v++) tot_v += m->vsel[v] ? 1 : 0;
    if (!tot_v) return EXTRUDE_NONE;
    bool* fin = calloc(nf + 1, sizeof *fin);
    bool* ein = calloc(ne + 1, sizeof *ein);
    bool* lin = calloc(nl + 1, sizeof *lin);
    uint32_t* nin = calloc(ne + 1, sizeof *nin);  // input faces using each edge
    uint32_t* ntot = calloc(ne + 1, sizeof *ntot); // faces using each edge
    // per edge: the first loop (and its face) of an input face and of a non-input face running along it
    uint32_t* ein_l = malloc(sizeof *ein_l * 4 * (ne + 1));
    uint32_t *ein_f = ein_l ? ein_l + (ne + 1) : NULL, *eout_l = ein_l ? ein_l + 2 * (ne + 1) : NULL;
    uint32_t* eout_f = ein_l ? ein_l + 3 * (ne + 1) : NULL;
    uint32_t* remap = malloc(sizeof *remap * (nv + 1));
    uint32_t* lpe = malloc(sizeof *lpe * (m->loop_count + 1)); // edge of each loop (from its vertex to the next)
    if (!fin || !ein || !lin || !nin || !ntot || !ein_l || !remap || !lpe) {
        free(fin), free(ein), free(lin), free(nin), free(ntot), free(ein_l), free(remap), free(lpe);
        return EXTRUDE_NONE;
    }
    EdgeMap em;
    em_init(&em, ne + 1);
    for (uint32_t e = 0; e < ne; e++) {
        bool added;
        em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
        ein_l[e] = ein_f[e] = eout_l[e] = eout_f[e] = UINT32_MAX;
    }
    uint32_t tot_f = 0, tot_e = 0;
    for (uint32_t f = 0; f < nf; f++) {
        fin[f] = mesh_face_selected(m, f);
        tot_f += fin[f] ? 1 : 0;
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t e = em_get(&em, m->loops[s + i], m->loops[s + (i + 1) % n]);
            lpe[s + i] = e;
            if (e == UINT32_MAX) continue;
            ntot[e]++;
            if (fin[f]) nin[e]++;
            if (fin[f] && ein_l[e] == UINT32_MAX) ein_l[e] = s + i, ein_f[e] = f;
            if (!fin[f] && eout_l[e] == UINT32_MAX) eout_l[e] = s + i, eout_f[e] = f;
        }
    }
    for (uint32_t e = 0; e < ne; e++) {
        ein[e] = mode == SELECT_FACE ? nin[e] > 0 : (m->vsel[m->edges[e][0]] && m->vsel[m->edges[e][1]]);
        tot_e += ein[e] ? 1 : 0;
    }
    for (uint32_t e = 0; e < nl; e++) {
        lin[e] = mode != SELECT_FACE && m->vsel[m->loose[e][0]] && m->vsel[m->loose[e][1]];
        tot_e += lin[e] ? 1 : 0;
    }
    enum { X_NONE, X_ELEM, X_VERTS } kind = X_NONE;
    if (mode == SELECT_VERTEX) kind = (tot_v == 1 || tot_e == 0) ? X_VERTS : X_ELEM;
    else if (mode == SELECT_EDGE) kind = tot_e ? X_ELEM : X_NONE;
    else kind = tot_f ? X_ELEM : X_NONE;

    for (uint32_t v = 0; v < nv; v++) remap[v] = UINT32_MAX;
    ExtrudeResult result = EXTRUDE_NONE;
    bool moved_faces = false; // faces left their vertices (only then can vertices end unused)
    if (kind == X_VERTS) {
        for (uint32_t v = 0; v < nv; v++) {
            if (!m->vsel[v]) continue;
            remap[v] = mesh_dup_vert(m, v);
            mesh_add_loose_edge(m, v, remap[v]);
        }
        result = EXTRUDE_VERTS;
    } else if (kind == X_ELEM) {
        bool delorig = false;
        vec3 nsum = v3(0, 0, 0);
        for (uint32_t e = 0; e < ne; e++)
            if (ein[e] && ntot[e] > nin[e]) delorig = true;
        // duplicates: the vertices of the input faces and edges, and (vertex mode) the vertices on no input edge
        bool* touched = calloc(nv + 1, sizeof *touched);
        for (uint32_t f = 0; f < nf; f++) {
            if (!fin[f]) continue;
            nsum = v3_add(nsum, mesh_face_normal(m, f));
            for (uint32_t i = 0; i < m->face_size[f]; i++) touched[m->loops[m->face_start[f] + i]] = true;
        }
        for (uint32_t e = 0; e < ne; e++)
            if (ein[e]) touched[m->edges[e][0]] = touched[m->edges[e][1]] = true;
        for (uint32_t e = 0; e < nl; e++)
            if (lin[e]) touched[m->loose[e][0]] = touched[m->loose[e][1]] = true;
        for (uint32_t v = 0; v < nv; v++) {
            bool lone = mode == SELECT_VERTEX && m->vsel[v] && !touched[v];
            if (touched[v] || lone) remap[v] = mesh_dup_vert(m, v);
            if (lone) mesh_add_loose_edge(m, v, remap[v]);
        }
        free(touched);
        // side quads of the boundary: face edges with fewer than two input faces and the input loose edges
        typedef struct Side { uint32_t a, b, nb_face; float uva[2], uvb[2]; } Side;
        uint32_t ns = 0;
        Side* sides = malloc(sizeof *sides * (ne + nl + 1));
        for (uint32_t e = 0; e < ne && sides; e++) {
            if (!ein[e] || nin[e] >= 2) continue;
            Side sd = { m->edges[e][0], m->edges[e][1], UINT32_MAX, { 0, 0 }, { 0, 0 } };
            // orientation: as the input face's loop on the edge (the duplicate region), else as the edge's face
            uint32_t lref = ein_l[e], fref = ein_f[e];
            // the face across the side quad's edge after the extrusion (kept: non-input, or the flipped input)
            uint32_t lnb = eout_l[e], fnb = eout_f[e];
            if (fnb == UINT32_MAX && !delorig) lnb = lref, fnb = fref;
            if (lref == UINT32_MAX && nin[e] == 0) lref = eout_l[e];
            if (lref != UINT32_MAX) {
                uint32_t a = m->loops[lref];
                uint32_t b = a == sd.a ? sd.b : sd.a;
                // the quad runs along the input face's direction, or against the edge's (non-input) face
                if (nin[e] > 0) sd.a = a, sd.b = b;
                else sd.a = b, sd.b = a;
            }
            if (fnb == UINT32_MAX && fref != UINT32_MAX) lnb = lref, fnb = fref; // a border: the region's face
            if (fnb != UINT32_MAX) { // the neighbor's UVs at the edge's two vertices (read before any flip)
                sd.nb_face = fnb;
                uint32_t s = m->face_start[fnb], n = m->face_size[fnb], k = lnb - s;
                uint32_t l0 = lnb, l1 = s + (k + 1) % n;
                uint32_t la = m->loops[l0] == sd.a ? l0 : l1, lb = m->loops[l0] == sd.a ? l1 : l0;
                for (int c = 0; c < 2; c++) sd.uva[c] = m->uv[la][c], sd.uvb[c] = m->uv[lb][c];
            }
            sides[ns++] = sd;
        }
        for (uint32_t e = 0; e < nl && sides; e++)
            if (lin[e]) sides[ns++] = (Side){ m->loose[e][0], m->loose[e][1], UINT32_MAX, { 0, 0 }, { 0, 0 } };
        // faces: moved to the duplicates (the originals deleted), or kept flipped beside a copy
        for (uint32_t f = 0; f < nf; f++) {
            if (!fin[f]) continue;
            uint32_t s = m->face_start[f], n = m->face_size[f];
            if (delorig) {
                for (uint32_t i = 0; i < n; i++) m->loops[s + i] = remap[m->loops[s + i]];
                moved_faces = true;
                continue;
            }
            uint32_t* vs = malloc(sizeof *vs * n);
            float (*uv)[2] = malloc(sizeof *uv * n);
            if (!vs || !uv) {
                free(vs), free(uv);
                continue;
            }
            for (uint32_t i = 0; i < n; i++) {
                vs[i] = remap[m->loops[s + i]];
                uv[i][0] = m->uv[s + i][0];
                uv[i][1] = m->uv[s + i][1];
            }
            mesh_add_face_uv(m, vs, (const float(*)[2])uv, n);
            uint32_t nfi = m->face_count - 1;
            m->face_mat[nfi] = m->face_mat[f];
            m->fflag[nfi] = m->fflag[f];
            m->face_pick[nfi] = m->face_pick[f];
            s = m->face_start[f]; // the arrays may have moved
            for (uint32_t i = 0; i < n / 2; i++) { // flip the original: reverse its corners
                uint32_t j = n - 1 - i, tv = m->loops[s + i];
                m->loops[s + i] = m->loops[s + j];
                m->loops[s + j] = tv;
                float t0 = m->uv[s + i][0], t1 = m->uv[s + i][1];
                m->uv[s + i][0] = m->uv[s + j][0], m->uv[s + i][1] = m->uv[s + j][1];
                m->uv[s + j][0] = t0, m->uv[s + j][1] = t1;
                uint8_t tf = m->lflag[s + i];
                m->lflag[s + i] = m->lflag[s + j];
                m->lflag[s + j] = tf;
            }
            free(vs);
            free(uv);
        }
        for (uint32_t i = 0; i < ns; i++) {
            Side sd = sides[i];
            uint32_t quad[4] = { sd.a, sd.b, remap[sd.b], remap[sd.a] };
            float uv[4][2] = { { 0 } };
            if (sd.nb_face != UINT32_MAX) {
                for (int k = 0; k < 2; k++) {
                    uv[0][k] = uv[3][k] = sd.uva[k];
                    uv[1][k] = uv[2][k] = sd.uvb[k];
                }
            }
            mesh_add_face_uv(m, quad, (const float(*)[2])uv, 4);
            if (sd.nb_face != UINT32_MAX) {
                m->face_mat[m->face_count - 1] = m->face_mat[sd.nb_face];
                m->fflag[m->face_count - 1] = m->fflag[sd.nb_face];
            }
        }
        // input loose edges are now edges of their quads
        uint32_t k = 0;
        for (uint32_t e = 0; e < m->loose_count; e++) {
            if (e < nl && lin[e]) continue;
            m->loose[k][0] = m->loose[e][0];
            m->loose[k++][1] = m->loose[e][1];
        }
        m->loose_count = k;
        free(sides);
        if (tot_f) *normal = v3_norm(nsum);
        result = tot_f ? EXTRUDE_REGION : (tot_e ? EXTRUDE_EDGES : EXTRUDE_VERTS);
    }

    if (result != EXTRUDE_NONE) {
        // Only the new geometry stays selected.
        for (uint32_t i = 0; i < m->vert_count; i++) m->vsel[i] = false;
        for (uint32_t i = 0; i < nv; i++)
            if (remap[i] != UINT32_MAX) m->vsel[remap[i]] = true;
        if (moved_faces) mesh_compact(m); // interior vertices of an extruded region are no longer used
        mesh_rebuild(m);
    }
    em_free(&em);
    free(fin), free(ein), free(lin), free(nin), free(ntot), free(ein_l), free(remap), free(lpe);
    return result;
}

ExtrudeResult mesh_extrude(Mesh* m, vec3* normal) { return mesh_extrude_mode(m, SELECT_VERTEX, normal); }

// mesh_ray_hit over the pool for large meshes: the nearest hit of each chunk of triangles.
#define RAY_CHUNK 65536

typedef struct RayJob {
    const Mesh* m;
    vec3 ro, rd;
    float* best;
    uint32_t* face;
} RayJob;

static void ray_chunk(void* arg, int c) {
    RayJob* j = arg;
    const Mesh* m = j->m;
    uint32_t t0 = (uint32_t)c * RAY_CHUNK, t1 = t0 + RAY_CHUNK < m->tri_count ? t0 + RAY_CHUNK : m->tri_count;
    float best = -1.0f;
    uint32_t face = 0;
    vec3 ro = j->ro, rd = j->rd;
    for (uint32_t t = t0; t < t1; t++) {
        const float* a = m->rverts[m->rindices[t * 3]].pos;
        const float* b = m->rverts[m->rindices[t * 3 + 1]].pos;
        const float* cc = m->rverts[m->rindices[t * 3 + 2]].pos;
        vec3 v0 = v3(a[0], a[1], a[2]);
        vec3 e1 = v3_sub(v3(b[0], b[1], b[2]), v0);
        vec3 e2 = v3_sub(v3(cc[0], cc[1], cc[2]), v0);
        vec3 pv = v3_cross(rd, e2);
        float det = v3_dot(e1, pv);
        if (fabsf(det) < 1e-12f) continue;
        float inv_det = 1.0f / det;
        vec3 tv = v3_sub(ro, v0);
        float u = v3_dot(tv, pv) * inv_det;
        if (u < 0.0f || u > 1.0f) continue;
        vec3 qv = v3_cross(tv, e1);
        float v = v3_dot(rd, qv) * inv_det;
        if (v < 0.0f || u + v > 1.0f) continue;
        float d = v3_dot(e2, qv) * inv_det;
        if (d > 0.0f && (best < 0.0f || d < best)) {
            best = d;
            face = m->tri_face[t];
        }
    }
    j->best[c] = best;
    j->face[c] = face;
}

// Every triangle (no acceleration structure: the mesh changes all the time in Edit Mode). The first of the nearest
// hits wins, in chunks or not.
float mesh_ray_hit(const Mesh* m, vec3 ro, vec3 rd, uint32_t* face) {
    int chunks = (int)((m->tri_count + RAY_CHUNK - 1) / RAY_CHUNK);
    float best_buf[1];
    uint32_t face_buf[1];
    RayJob j = { m, ro, rd, best_buf, face_buf };
    if (chunks > 1) {
        j.best = malloc(sizeof *j.best * (size_t)chunks);
        j.face = malloc(sizeof *j.face * (size_t)chunks);
        if (!j.best || !j.face) {
            free(j.best);
            free(j.face);
            return -1.0f;
        }
        tl_parallel_for(chunks, ray_chunk, &j);
    } else {
        j.best[0] = -1.0f;
        if (chunks) ray_chunk(&j, 0);
        chunks = 1;
    }
    float best = -1.0f;
    for (int c = 0; c < chunks; c++)
        if (j.best[c] > 0.0f && (best < 0.0f || j.best[c] < best)) {
            best = j.best[c];
            if (face) *face = j.face[c];
        }
    if (j.best != best_buf) {
        free(j.best);
        free(j.face);
    }
    return best;
}

// ---------------------------------------------------------------------------
// Seams and UV bookkeeping
// ---------------------------------------------------------------------------

uint32_t mesh_mark_seams(Mesh* m, bool seam) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!mesh_edge_selected(m, e) || mesh_edge_seam(m, e) == seam) continue;
        m->eflag[e] = (uint8_t)(seam ? m->eflag[e] | MESH_EDGE_SEAM : m->eflag[e] & ~MESH_EDGE_SEAM);
        n++;
    }
    if (n) m->overlay_dirty = true;
    return n;
}

// Sets or clears flag on the edges of the vertex pairs (those that don't exist are skipped).
static void set_edge_flag_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n, uint8_t flag, bool on) {
    if (!n || !m->edge_count) return;
    EdgeMap em;
    em_init(&em, m->edge_count);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        bool added;
        em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = em_get(&em, pairs[i][0], pairs[i][1]);
        if (e == UINT32_MAX) continue;
        m->eflag[e] = (uint8_t)(on ? m->eflag[e] | flag : m->eflag[e] & ~flag);
    }
    em_free(&em);
    m->overlay_dirty = true;
}

void mesh_set_seam_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n, bool seam) {
    set_edge_flag_pairs(m, pairs, n, MESH_EDGE_SEAM, seam);
}

void mesh_set_sharp_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n, bool sharp) {
    set_edge_flag_pairs(m, pairs, n, MESH_EDGE_SHARP, sharp);
    mesh_shading_changed(m);
}

float* mesh_edge_values(Mesh* m, bool crease) {
    float** a = crease ? &m->ecrease : &m->ebweight;
    if (!*a) *a = calloc(m->edge_count ? m->edge_count : 1, sizeof **a);
    return *a;
}

static void set_edge_value_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* values, uint32_t n, bool crease) {
    if (!n || !m->edge_count) return;
    float* dst = mesh_edge_values(m, crease);
    if (!dst) return;
    EdgeMap em;
    em_init(&em, m->edge_count);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        bool added;
        em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = em_get(&em, pairs[i][0], pairs[i][1]);
        if (e != UINT32_MAX) dst[e] = clampf(values[i], 0.0f, 1.0f);
    }
    em_free(&em);
    m->overlay_dirty = true;
}

void mesh_set_edge_crease_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* values, uint32_t n) {
    set_edge_value_pairs(m, pairs, values, n, true);
}

void mesh_set_edge_bweight_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* values, uint32_t n) {
    set_edge_value_pairs(m, pairs, values, n, false);
}

uint32_t mesh_seam_count(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) n += mesh_edge_seam(m, e) ? 1 : 0;
    return n;
}

uint32_t* mesh_loop_edges(const Mesh* m) {
    uint32_t* out = malloc(sizeof *out * (m->loop_count ? m->loop_count : 1));
    if (!out) return NULL;
    EdgeMap em;
    em_init(&em, m->edge_count + 1);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        bool added;
        em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) out[s + i] = em_get(&em, m->loops[s + i], m->loops[s + (i + 1) % n]);
    }
    em_free(&em);
    return out;
}

uint32_t* mesh_loop_faces(const Mesh* m) {
    uint32_t* out = malloc(sizeof *out * (m->loop_count ? m->loop_count : 1));
    if (!out) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t i = 0; i < m->face_size[f]; i++) out[m->face_start[f] + i] = f;
    return out;
}

void mesh_uv_changed(Mesh* m) { m->uv_revision++; }

bool mesh_uv_map_add(Mesh* m, const char* name) {
    if (!m->no_uv || !m->uv) return false;
    m->no_uv = false;
    snprintf(m->uv_name, sizeof m->uv_name, "%s", name && name[0] ? name : "UVMap");
    for (uint32_t f = 0; f < m->face_count; f++) { // Blender's ED_mesh_uv_loop_reset (the same as uv_reset)
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            if (n == 4) {
                static const float sq[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
                m->uv[s + i][0] = sq[i][0];
                m->uv[s + i][1] = sq[i][1];
            } else {
                float a = 2.0f * TL_PI * (float)i / (float)n - TL_PI * 0.75f;
                m->uv[s + i][0] = 0.5f + 0.5f * cosf(a);
                m->uv[s + i][1] = 0.5f + 0.5f * sinf(a);
            }
        }
    }
    mesh_uv_changed(m);
    return true;
}

bool mesh_uv_map_remove(Mesh* m) {
    if (m->no_uv) return false;
    m->no_uv = true;
    if (m->uv) memset(m->uv, 0, sizeof *m->uv * m->loop_count);
    for (uint32_t l = 0; m->lflag && l < m->loop_count; l++) m->lflag[l] = 0; // pins and the UV selection go with it
    mesh_uv_changed(m);
    return true;
}

// ---------------------------------------------------------------------------
// Mesh picking: faces assigned by hand to a bone
// ---------------------------------------------------------------------------

// Index + 1 of a bone name in the table (added when missing and add is set), 0 when absent or without memory.
static uint16_t pick_name_index(Mesh* m, const char* bone, bool add) {
    for (int i = 0; i < m->pick_name_count; i++)
        if (strcmp(m->pick_names[i], bone) == 0) return (uint16_t)(i + 1);
    if (!add || m->pick_name_count >= 65535) return 0;
    char (*names)[TL_VGROUP_NAME_LEN] = realloc(m->pick_names, sizeof *names * (size_t)(m->pick_name_count + 1));
    if (!names) return 0;
    m->pick_names = names;
    snprintf(names[m->pick_name_count], TL_VGROUP_NAME_LEN, "%s", bone);
    return (uint16_t)++m->pick_name_count;
}

// Drops the names no face uses any more (the table stays small after many reassignments).
static void pick_names_compact(Mesh* m) {
    if (!m->pick_name_count) return;
    uint16_t* remap = calloc((size_t)m->pick_name_count + 1, sizeof *remap);
    if (!remap) return;
    for (uint32_t f = 0; f < m->face_count; f++) remap[m->face_pick[f]] = 1;
    remap[0] = 0; // automatic faces stay automatic
    int n = 0;
    for (int i = 0; i < m->pick_name_count; i++) {
        if (!remap[i + 1]) continue;
        if (n != i) memcpy(m->pick_names[n], m->pick_names[i], sizeof m->pick_names[n]);
        remap[i + 1] = (uint16_t)++n;
    }
    for (uint32_t f = 0; f < m->face_count; f++) m->face_pick[f] = remap[m->face_pick[f]];
    m->pick_name_count = n;
    if (!n) {
        free(m->pick_names);
        m->pick_names = NULL;
    }
    free(remap);
}

uint32_t mesh_pick_assign(Mesh* m, const char* bone) {
    uint16_t k = bone && bone[0] ? pick_name_index(m, bone, true) : 0;
    if (bone && bone[0] && !k) return 0;
    uint32_t changed = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!mesh_face_selected(m, f) || m->face_pick[f] == k) continue;
        m->face_pick[f] = k;
        changed++;
    }
    pick_names_compact(m);
    if (changed) m->pick_revision++;
    return changed;
}

bool mesh_pick_set_face(Mesh* m, uint32_t f, const char* bone) {
    if (f >= m->face_count) return false;
    uint16_t k = bone && bone[0] ? pick_name_index(m, bone, true) : 0;
    if (bone && bone[0] && !k) return false;
    m->face_pick[f] = k;
    m->pick_revision++;
    return true;
}

const char* mesh_pick_face_bone(const Mesh* m, uint32_t f) {
    if (f >= m->face_count || !m->face_pick || !m->face_pick[f] || m->face_pick[f] > m->pick_name_count) return NULL;
    return m->pick_names[m->face_pick[f] - 1];
}

void mesh_pick_rename(Mesh* m, const char* old_name, const char* new_name) {
    for (int i = 0; i < m->pick_name_count; i++)
        if (strcmp(m->pick_names[i], old_name) == 0) {
            snprintf(m->pick_names[i], TL_VGROUP_NAME_LEN, "%s", new_name);
            m->pick_revision++;
        }
}

uint32_t mesh_pick_select(Mesh* m, const char* bone) {
    uint16_t k = bone && bone[0] ? pick_name_index(m, bone, false) : 0;
    if (!k) return 0;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++)
        if (m->face_pick[f] == k) {
            mesh_select_face(m, f, true);
            n++;
        }
    if (n) m->overlay_dirty = true;
    return n;
}

uint32_t mesh_pick_face_count(const Mesh* m, const char* bone) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count && m->face_pick; f++) {
        if (!m->face_pick[f]) continue;
        if (!bone || strcmp(mesh_pick_face_bone(m, f), bone) == 0) n++;
    }
    return n;
}

void mesh_add_loose_pairs(Mesh* m, const uint32_t (*pairs)[2], uint32_t n) {
    if (!n) return;
    EdgeMap em; // the face edges and the loose ones so far: a pair is added once
    em_init(&em, m->edge_count + m->loose_count + n);
    bool added;
    for (uint32_t e = 0; e < m->edge_count; e++) em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
    for (uint32_t e = 0; e < m->loose_count; e++) em_get_or_add(&em, m->loose[e][0], m->loose[e][1], e, &added);
    for (uint32_t i = 0; i < n; i++) {
        if (pairs[i][0] == pairs[i][1] || pairs[i][0] >= m->vert_count || pairs[i][1] >= m->vert_count) continue;
        em_get_or_add(&em, pairs[i][0], pairs[i][1], 0, &added);
        if (added) mesh_add_loose_edge(m, pairs[i][0], pairs[i][1]);
    }
    em_free(&em);
}

// --- Creases and bevel weights -----------------------------------------------------------------------------------

static float* edge_values(Mesh* m, float** arr) {
    if (!*arr) *arr = calloc(m->edge_count ? m->edge_count : 1, sizeof **arr);
    return *arr;
}

void mesh_set_edge_crease(Mesh* m, uint32_t e, float v) {
    if (e >= m->edge_count || !edge_values(m, &m->ecrease)) return;
    m->ecrease[e] = clampf(v, 0.0f, 1.0f);
}

void mesh_set_edge_bweight(Mesh* m, uint32_t e, float v) {
    if (e >= m->edge_count || !edge_values(m, &m->ebweight)) return;
    m->ebweight[e] = clampf(v, 0.0f, 1.0f);
}

static uint32_t mark_values(Mesh* m, float** arr, float v) {
    v = clampf(v, 0.0f, 1.0f);
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        if (!mesh_edge_selected(m, e)) continue;
        if (!edge_values(m, arr)) return n;
        if ((*arr)[e] != v) n++;
        (*arr)[e] = v;
    }
    if (n) m->revision++; // the modifiers that read them (Subdivision Surface, Bevel) evaluate again
    return n;
}

uint32_t mesh_mark_crease(Mesh* m, float v) { return mark_values(m, &m->ecrease, v); }
uint32_t mesh_mark_bweight(Mesh* m, float v) { return mark_values(m, &m->ebweight, v); }

uint32_t mesh_find_edge(const Mesh* m, uint32_t a, uint32_t b) {
    uint32_t lo = a < b ? a : b, hi = a < b ? b : a;
    for (uint32_t e = 0; e < m->edge_count; e++)
        if (m->edges[e][0] == lo && m->edges[e][1] == hi) return e;
    return UINT32_MAX;
}

void mesh_set_edge_value_pairs(Mesh* m, const uint32_t (*pairs)[2], const float* vals, uint32_t n, bool bweight) {
    if (!n || !m->edge_count) return;
    EdgeMap em;
    em_init(&em, m->edge_count + 1);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        bool added;
        em_get_or_add(&em, m->edges[e][0], m->edges[e][1], e, &added);
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t e = em_get(&em, pairs[i][0], pairs[i][1]);
        if (e == UINT32_MAX) continue;
        if (bweight) mesh_set_edge_bweight(m, e, vals[i]);
        else mesh_set_edge_crease(m, e, vals[i]);
    }
    em_free(&em);
}

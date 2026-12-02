// The operations of the Weights menu and of the Sculpt Curves menus (mode_ops.h).
#include "mode_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "skin_layers.h"

static bool group_ok(const Mesh* m, int g) { return m && g >= 0 && g < m->vgroup_count; }

static uint32_t weights_normalize_group_groups(Mesh* m, int group) {
    if (!group_ok(m, group)) return 0;
    float top = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) top = fmaxf(top, mesh_weight(m, group, v));
    if (top <= 0.0f || top == 1.0f) return 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float w = mesh_weight(m, group, v);
        if (w <= 0.0f) continue;
        mesh_set_weight(m, group, v, w / top);
        n++;
    }
    if (n) mesh_weights_changed(m);
    return n;
}

static uint32_t weights_invert_groups(Mesh* m, int group) {
    if (!group_ok(m, group)) return 0;
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, group, v, 1.0f - mesh_weight(m, group, v));
    if (m->vert_count) mesh_weights_changed(m);
    return m->vert_count;
}

static uint32_t weights_clean_groups(Mesh* m, int group, float limit) {
    if (!m || group >= m->vgroup_count) return 0;
    uint32_t n = 0;
    for (int g = group < 0 ? 0 : group; g < (group < 0 ? m->vgroup_count : group + 1); g++)
        for (uint32_t v = 0; v < m->vert_count; v++) {
            float w = mesh_weight(m, g, v);
            if (w <= 0.0f || w > limit) continue;
            mesh_set_weight(m, g, v, 0.0f);
            n++;
        }
    if (n) mesh_weights_changed(m);
    return n;
}

static uint32_t weights_quantize_groups(Mesh* m, int group, int steps) {
    if (!group_ok(m, group)) return 0;
    if (steps < 1) steps = 1;
    if (steps > 100) steps = 100;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float w = mesh_weight(m, group, v), q = floorf(w * (float)steps + 0.5f) / (float)steps;
        if (q == w) continue;
        mesh_set_weight(m, group, v, q);
        n++;
    }
    if (n) mesh_weights_changed(m);
    return n;
}

static uint32_t weights_levels_groups(Mesh* m, int group, float offset, float gain) {
    if (!group_ok(m, group)) return 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        float w = mesh_weight(m, group, v);
        if (w <= 0.0f) continue; // the vertices of the group, as Blender's
        float q = clampf((w + offset) * gain, 0.0f, 1.0f);
        if (q == w) continue;
        mesh_set_weight(m, group, v, q);
        n++;
    }
    if (n) mesh_weights_changed(m);
    return n;
}

static uint32_t weights_smooth_groups(Mesh* m, int group, float factor, int iterations) {
    if (!group_ok(m, group) || !m->vert_count || factor <= 0.0f || iterations < 1) return 0;
    float* w = malloc(sizeof *w * m->vert_count);
    float* sum = malloc(sizeof *sum * m->vert_count);
    uint32_t* cnt = malloc(sizeof *cnt * m->vert_count);
    uint32_t n = 0;
    if (w && sum && cnt) {
        for (uint32_t v = 0; v < m->vert_count; v++) w[v] = mesh_weight(m, group, v);
        if (factor > 1.0f) factor = 1.0f;
        for (int it = 0; it < iterations && it < 200; it++) {
            memset(sum, 0, sizeof *sum * m->vert_count);
            memset(cnt, 0, sizeof *cnt * m->vert_count);
            for (uint32_t e = 0; e < m->edge_count; e++) {
                uint32_t a = m->edges[e][0], b = m->edges[e][1];
                sum[a] += w[b], cnt[a]++;
                sum[b] += w[a], cnt[b]++;
            }
            for (uint32_t v = 0; v < m->vert_count; v++)
                if (cnt[v]) w[v] += (sum[v] / (float)cnt[v] - w[v]) * factor;
        }
        for (uint32_t v = 0; v < m->vert_count; v++) {
            if (fabsf(w[v] - mesh_weight(m, group, v)) <= 1e-7f) continue;
            mesh_set_weight(m, group, v, w[v]);
            n++;
        }
        if (n) mesh_weights_changed(m);
    }
    free(w), free(sum), free(cnt);
    return n;
}

typedef struct MirrorKey {
    float y;
    uint32_t v;
} MirrorKey;

static int cmp_mirror(const void* a, const void* b) {
    float x = ((const MirrorKey*)a)->y, y = ((const MirrorKey*)b)->y;
    return x < y ? -1 : x > y;
}

static uint32_t weights_mirror_groups(Mesh* m, int group, bool flip_names, float tol, int* other, uint32_t* unmatched) {
    if (other) *other = group;
    if (unmatched) *unmatched = 0;
    if (!group_ok(m, group) || !m->vert_count) return 0;
    int dst = group;
    if (flip_names) {
        char flipped[TL_VGROUP_NAME_LEN];
        bone_mirror_name(m->vgroups[group].name, flipped, (int)sizeof flipped);
        if (strcmp(flipped, m->vgroups[group].name) != 0) {
            dst = mesh_vgroup_find(m, flipped);
            if (dst < 0) {
                int keep = m->vgroup_active;
                dst = mesh_vgroup_add(m, flipped);
                m->vgroup_active = keep;
                if (dst < 0) return 0;
            }
        }
    }
    if (other) *other = dst;
    uint32_t nv = m->vert_count, n = 0, lost = 0;
    MirrorKey* keys = malloc(sizeof *keys * nv);
    uint32_t* mirror = malloc(sizeof *mirror * nv);
    float* wa = malloc(sizeof *wa * nv);
    float* wb = malloc(sizeof *wb * nv);
    if (keys && mirror && wa && wb) {
        for (uint32_t v = 0; v < nv; v++) keys[v].y = m->co[v].y, keys[v].v = v;
        qsort(keys, nv, sizeof *keys, cmp_mirror);
        if (tol <= 0.0f) tol = 1e-4f;
        for (uint32_t v = 0; v < nv; v++) { // the vertex at (-x, y, z): among those with a near y
            vec3 p = v3(-m->co[v].x, m->co[v].y, m->co[v].z);
            uint32_t lo = 0, hi = nv;
            while (lo < hi) {
                uint32_t mid = (lo + hi) / 2;
                if (keys[mid].y < p.y - tol) lo = mid + 1;
                else hi = mid;
            }
            float best = tol;
            mirror[v] = UINT32_MAX;
            for (uint32_t k = lo; k < nv && keys[k].y <= p.y + tol; k++) {
                float d = v3_len(v3_sub(m->co[keys[k].v], p));
                if (d <= best) best = d, mirror[v] = keys[k].v;
            }
            if (mirror[v] == UINT32_MAX) lost++;
            wa[v] = mesh_weight(m, group, v);
            wb[v] = mesh_weight(m, dst, v);
        }
        for (uint32_t v = 0; v < nv; v++) {
            uint32_t o = mirror[v];
            if (o == UINT32_MAX) continue;
            // the other side's group takes this side's weights; with two groups this one takes the other's
            if (wa[o] != mesh_weight(m, dst, v)) n++;
            mesh_set_weight(m, dst, v, wa[o]);
            if (dst != group) mesh_set_weight(m, group, v, wb[o]);
        }
        if (n || dst != group) mesh_weights_changed(m);
    }
    free(keys), free(mirror), free(wa), free(wb);
    if (unmatched) *unmatched = lost;
    return n;
}

static uint32_t weights_fill_groups(Mesh* m, int group, float w) {
    if (!group_ok(m, group)) return 0;
    w = clampf(w, 0.0f, 1.0f);
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (mesh_weight(m, group, v) == w) continue;
        mesh_set_weight(m, group, v, w);
        n++;
    }
    if (n) mesh_weights_changed(m);
    return n;
}

// With skin layers (skin_layers.h) each operator works on the active layer; locked groups stay as they are.
uint32_t weights_normalize_group(Mesh* m, int group) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_normalize_group_groups(m, group);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_invert(Mesh* m, int group) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_invert_groups(m, group);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_clean(Mesh* m, int group, float limit) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_clean_groups(m, group, limit);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_quantize(Mesh* m, int group, int steps) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_quantize_groups(m, group, steps);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_levels(Mesh* m, int group, float offset, float gain) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_levels_groups(m, group, offset, gain);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_smooth(Mesh* m, int group, float factor, int iterations) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_smooth_groups(m, group, factor, iterations);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_mirror(Mesh* m, int group, bool flip_names, float tol, int* other, uint32_t* unmatched) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_mirror_groups(m, group, flip_names, tol, other, unmatched);
    skin_tool_end(m, &guard, false);
    return n;
}

uint32_t weights_fill(Mesh* m, int group, float w) {
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    uint32_t n = weights_fill_groups(m, group, w);
    skin_tool_end(m, &guard, false);
    return n;
}

Mesh* weights_active_mesh(Scene* s, int* group) {
    if (!s || s->active < 0 || s->active >= s->object_count) return NULL;
    const Object* o = &s->objects[s->active];
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    Mesh* m = &s->meshes[o->mesh];
    if (m->vgroup_active < 0 || m->vgroup_active >= m->vgroup_count) return NULL;
    if (group) *group = m->vgroup_active;
    return m;
}

// --- Sculpt Curves --------------------------------------------------------------------------------------------------

uint32_t hair_select_all(Hair* h, int action) {
    if (!h || !h->guides.sel) return 0;
    uint32_t n = 0;
    for (uint32_t c = 0; c < h->guides.count; c++) {
        float now = h->guides.sel[c], want = action == 0 ? 1.0f : action == 1 ? 0.0f : 1.0f - now;
        if (want == now) continue;
        h->guides.sel[c] = want;
        n++;
    }
    return n;
}

uint32_t hair_select_random(Hair* h, float ratio, uint32_t seed) {
    if (!h || !h->guides.sel) return 0;
    uint32_t state = seed * 2654435761u + 0x9E3779B9u, n = 0;
    if (!state) state = 1;
    for (uint32_t c = 0; c < h->guides.count; c++) {
        state ^= state << 13, state ^= state >> 17, state ^= state << 5;
        float want = (float)(state >> 8) / 16777216.0f < ratio ? 1.0f : 0.0f;
        if (want == h->guides.sel[c]) continue;
        h->guides.sel[c] = want;
        n++;
    }
    return n;
}

uint32_t hair_selected_count(const Hair* h) {
    uint32_t n = 0;
    for (uint32_t c = 0; h && h->guides.sel && c < h->guides.count; c++) n += h->guides.sel[c] > 0.5f;
    return n;
}

Hair* hair_active(Scene* s) {
    if (!s || s->active < 0 || s->active >= s->object_count) return NULL;
    const Object* o = &s->objects[s->active];
    if (o->type != OBJ_HAIR || o->hair < 0 || o->hair >= s->hair_cap || !s->hairs[o->hair].used) return NULL;
    return &s->hairs[o->hair];
}

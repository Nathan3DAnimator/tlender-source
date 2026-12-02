// Skin weights in layers, locked groups, copy and transfer of weights (skin_layers.h; plan item I19).
#include "skin_layers.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t g_skin_rev = 1;

static void touch(SkinLayers* sl) { sl->revision = ++g_skin_rev; }

static void layer_free(SkinLayer* l, int groups) {
    for (int g = 0; l->w && g < groups; g++) free(l->w[g]);
    free(l->w);
    free(l->mask);
    memset(l, 0, sizeof *l);
}

void skin_free(SkinLayers* sl) {
    if (!sl) return;
    for (int i = 0; i < sl->count; i++) layer_free(&sl->layers[i], sl->group_count);
    free(sl->layers);
    free(sl->gnames);
    free(sl->locked);
    free(sl);
}

static float* dup_floats(const float* p, uint32_t n) {
    if (!p) return NULL;
    float* q = malloc(sizeof *q * (n ? n : 1));
    if (q && n) memcpy(q, p, sizeof *q * n);
    return q;
}

static bool layer_copy(SkinLayer* d, const SkinLayer* s, int groups, uint32_t verts) {
    *d = *s;
    d->mask = NULL;
    d->w = calloc(groups ? (size_t)groups : 1, sizeof *d->w);
    if (!d->w) return false;
    if (s->mask && !(d->mask = dup_floats(s->mask, verts))) return false;
    for (int g = 0; g < groups; g++)
        if (s->w[g] && !(d->w[g] = dup_floats(s->w[g], verts))) return false;
    return true;
}

SkinLayers* skin_copy(const SkinLayers* sl) {
    if (!sl) return NULL;
    SkinLayers* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    *c = *sl;
    c->layers = NULL, c->count = 0;
    c->gnames = calloc(sl->group_count ? (size_t)sl->group_count : 1, sizeof *c->gnames);
    c->locked = calloc(sl->group_count ? (size_t)sl->group_count : 1, 1);
    c->layers = calloc(sl->count ? (size_t)sl->count : 1, sizeof *c->layers);
    if (!c->gnames || !c->locked || !c->layers) {
        skin_free(c);
        return NULL;
    }
    if (sl->group_count) {
        memcpy(c->gnames, sl->gnames, sizeof *c->gnames * (size_t)sl->group_count);
        memcpy(c->locked, sl->locked, (size_t)sl->group_count);
    }
    for (int i = 0; i < sl->count; i++) {
        bool ok = layer_copy(&c->layers[i], &sl->layers[i], sl->group_count, sl->vert_count);
        c->count = i + 1;
        if (!ok) {
            skin_free(c);
            return NULL;
        }
    }
    return c;
}

static SkinLayers* skin_data(Mesh* m, bool create) {
    if (m->skl || !create) return m->skl;
    SkinLayers* sl = calloc(1, sizeof *sl);
    if (!sl) return NULL;
    sl->gnames = calloc(m->vgroup_count ? (size_t)m->vgroup_count : 1, sizeof *sl->gnames);
    sl->locked = calloc(m->vgroup_count ? (size_t)m->vgroup_count : 1, 1);
    if (!sl->gnames || !sl->locked) {
        skin_free(sl);
        return NULL;
    }
    for (int g = 0; g < m->vgroup_count; g++) memcpy(sl->gnames[g], m->vgroups[g].name, sizeof sl->gnames[g]);
    sl->group_count = m->vgroup_count;
    sl->vert_count = m->vert_count;
    touch(sl);
    m->skl = sl;
    return sl;
}

// The base layer: the groups as they are
static bool base_from_groups(Mesh* m, SkinLayer* l) {
    memset(l, 0, sizeof *l);
    snprintf(l->name, sizeof l->name, "Base");
    l->enabled = true;
    l->opacity = 1.0f;
    l->w = calloc(m->vgroup_count ? (size_t)m->vgroup_count : 1, sizeof *l->w);
    if (!l->w) return false;
    for (int g = 0; g < m->vgroup_count; g++) {
        bool any = false;
        for (uint32_t v = 0; v < m->vert_count && !any; v++) any = m->vgroups[g].w[v] > 0.0f;
        if (any && !(l->w[g] = dup_floats(m->vgroups[g].w, m->vert_count))) return false;
    }
    return true;
}

bool skin_sync(Mesh* m) {
    SkinLayers* sl = m->skl;
    if (!sl) return true;
    bool kept = true;
    if (sl->count && sl->vert_count != m->vert_count) { // the topology changed: the groups followed it, the layers did not
        for (int i = 0; i < sl->count; i++) layer_free(&sl->layers[i], sl->group_count);
        sl->count = 0, sl->active = 0, sl->editing = false;
        kept = false;
    }
    sl->vert_count = m->vert_count;
    bool same = sl->group_count == m->vgroup_count;
    for (int g = 0; same && g < m->vgroup_count; g++) same = strcmp(sl->gnames[g], m->vgroups[g].name) == 0;
    if (!same) {
        int ng = m->vgroup_count, og = sl->group_count;
        int* from = malloc(sizeof *from * (size_t)(ng ? ng : 1));
        uint8_t* used = calloc(og ? (size_t)og : 1, 1);
        char (*names)[TL_VGROUP_NAME_LEN] = calloc(ng ? (size_t)ng : 1, sizeof *names);
        uint8_t* locked = calloc(ng ? (size_t)ng : 1, 1);
        if (!from || !used || !names || !locked) {
            free(from), free(used), free(names), free(locked);
            return kept;
        }
        for (int g = 0; g < ng; g++) {
            from[g] = -1;
            for (int o = 0; o < og && from[g] < 0; o++)
                if (!used[o] && strcmp(sl->gnames[o], m->vgroups[g].name) == 0) from[g] = o, used[o] = 1;
        }
        // a group renamed in place: same index, neither name found on the other side
        for (int g = 0; g < ng && g < og; g++)
            if (from[g] < 0 && !used[g]) from[g] = g, used[g] = 1;
        for (int i = 0; i < sl->count; i++) {
            SkinLayer* l = &sl->layers[i];
            float** w = calloc(ng ? (size_t)ng : 1, sizeof *w);
            if (!w) continue;
            for (int g = 0; g < ng; g++)
                if (from[g] >= 0) w[g] = l->w[from[g]], l->w[from[g]] = NULL;
            for (int o = 0; o < og; o++) free(l->w[o]);
            free(l->w);
            l->w = w;
        }
        for (int g = 0; g < ng; g++) {
            memcpy(names[g], m->vgroups[g].name, sizeof names[g]);
            locked[g] = from[g] >= 0 ? sl->locked[from[g]] : 0;
        }
        free(sl->gnames), free(sl->locked);
        sl->gnames = names, sl->locked = locked;
        sl->group_count = ng;
        free(from), free(used);
        touch(sl);
    }
    if (!kept) {
        SkinLayer* ls = realloc(sl->layers, sizeof *ls);
        if (ls) {
            sl->layers = ls;
            if (base_from_groups(m, &ls[0])) sl->count = 1;
            else layer_free(&ls[0], sl->group_count);
        }
        touch(sl);
    }
    return kept;
}

// --- Locks -----------------------------------------------------------------------------------------------------

bool skin_group_locked(const Mesh* m, int group) {
    const SkinLayers* sl = m->skl;
    if (!sl || group < 0 || group >= m->vgroup_count) return false;
    if (group < sl->group_count && strcmp(sl->gnames[group], m->vgroups[group].name) == 0) return sl->locked[group] != 0;
    for (int g = 0; g < sl->group_count; g++)
        if (strcmp(sl->gnames[g], m->vgroups[group].name) == 0) return sl->locked[g] != 0;
    return false;
}

void skin_group_set_locked(Mesh* m, int group, bool locked) {
    if (group < 0 || group >= m->vgroup_count) return;
    if (!locked && !m->skl) return;
    SkinLayers* sl = skin_data(m, true);
    if (!sl) return;
    skin_sync(m);
    if (sl->locked[group] != (locked ? 1 : 0)) {
        sl->locked[group] = locked ? 1 : 0;
        touch(sl);
    }
}

int skin_locked_count(const Mesh* m) {
    int n = 0;
    for (int g = 0; m->skl && g < m->vgroup_count; g++) n += skin_group_locked(m, g) ? 1 : 0;
    return n;
}

void skin_lock_begin(SkinLockGuard* gd, const Mesh* m) {
    memset(gd, 0, sizeof *gd);
    if (!skin_locked_count(m)) return;
    gd->groups = m->vgroup_count;
    gd->verts = m->vert_count;
    gd->saved = calloc((size_t)gd->groups, sizeof *gd->saved);
    gd->other = calloc(gd->verts ? gd->verts : 1, sizeof *gd->other);
    if (!gd->saved || !gd->other) {
        free(gd->saved), free(gd->other);
        memset(gd, 0, sizeof *gd);
        return;
    }
    for (int g = 0; g < gd->groups; g++) {
        if (skin_group_locked(m, g)) gd->saved[g] = dup_floats(m->vgroups[g].w, gd->verts);
        else
            for (uint32_t v = 0; v < gd->verts; v++) gd->other[v] += m->vgroups[g].w[v];
    }
}

void skin_lock_end(SkinLockGuard* gd, Mesh* m, bool renormalize) {
    if (!gd->saved) return;
    bool ok = gd->groups <= m->vgroup_count && gd->verts == m->vert_count; // a tool may add groups at the end (Mirror)
    if (ok) {
        for (int g = 0; g < gd->groups; g++)
            if (gd->saved[g]) memcpy(m->vgroups[g].w, gd->saved[g], sizeof(float) * gd->verts);
        for (uint32_t v = 0; renormalize && v < gd->verts; v++) {
            float lock = 0.0f, other = 0.0f;
            for (int g = 0; g < m->vgroup_count; g++) {
                if (g < gd->groups && gd->saved[g]) lock += gd->saved[g][v];
                else other += m->vgroups[g].w[v];
            }
            if (other <= 0.0f || fabsf(other - gd->other[v]) < 1e-7f) continue; // untouched vertex
            float room = 1.0f - lock;
            if (room < 0.0f) room = 0.0f;
            float k = room / other;
            for (int g = 0; g < m->vgroup_count; g++)
                if (g >= gd->groups || !gd->saved[g]) m->vgroups[g].w[v] = clampf(m->vgroups[g].w[v] * k, 0.0f, 1.0f);
        }
        mesh_weights_changed(m);
    }
    for (int g = 0; g < gd->groups; g++) free(gd->saved[g]);
    free(gd->saved), free(gd->other);
    memset(gd, 0, sizeof *gd);
}

void skin_tool_begin(Mesh* m, SkinLockGuard* g) {
    memset(g, 0, sizeof *g);
    if (!m) return;
    skin_edit_begin(m);
    skin_lock_begin(g, m);
}

void skin_tool_end(Mesh* m, SkinLockGuard* g, bool renormalize) {
    if (!m) return;
    skin_lock_end(g, m, renormalize);
    skin_edit_end(m);
}

// --- Layers ----------------------------------------------------------------------------------------------------

bool skin_layers_enable(Mesh* m) {
    SkinLayers* sl = skin_data(m, true);
    if (!sl) return false;
    skin_sync(m);
    if (sl->count) return true;
    SkinLayer* ls = realloc(sl->layers, sizeof *ls);
    if (!ls) return false;
    sl->layers = ls;
    if (!base_from_groups(m, &ls[0])) {
        layer_free(&ls[0], sl->group_count);
        return false;
    }
    sl->count = 1, sl->active = 0, sl->editing = false;
    touch(sl);
    return true;
}

void skin_layers_flatten(Mesh* m) {
    SkinLayers* sl = m->skl;
    if (!sl || !sl->count) return;
    if (sl->editing) skin_edit_end(m);
    skin_layers_compose(m);
    for (int i = 0; i < sl->count; i++) layer_free(&sl->layers[i], sl->group_count);
    sl->count = 0, sl->active = 0;
    touch(sl);
    if (!skin_locked_count(m)) {
        skin_free(sl);
        m->skl = NULL;
    }
}

static SkinLayers* layers_ready(Mesh* m) {
    SkinLayers* sl = m->skl;
    if (!sl || !sl->count) return NULL;
    if (sl->editing) skin_edit_end(m);
    skin_sync(m);
    return sl->count ? sl : NULL;
}

static bool layer_insert(SkinLayers* sl, int at) {
    SkinLayer* ls = realloc(sl->layers, sizeof *ls * (size_t)(sl->count + 1));
    if (!ls) return false;
    sl->layers = ls;
    memmove(ls + at + 1, ls + at, sizeof *ls * (size_t)(sl->count - at));
    memset(&ls[at], 0, sizeof ls[at]);
    sl->count++;
    return true;
}

static void layer_unique_name(const SkinLayers* sl, int except, const char* want, char* out, size_t cap) {
    snprintf(out, cap, "%s", want && want[0] ? want : "Layer");
    for (int n = 1; n <= sl->count + 1; n++) {
        bool taken = false;
        for (int i = 0; i < sl->count && !taken; i++) taken = i != except && strcmp(sl->layers[i].name, out) == 0;
        if (!taken) return;
        snprintf(out, cap, "%.*s.%03d", (int)cap - 6, want && want[0] ? want : "Layer", n);
    }
}

int skin_layer_add(Mesh* m, const char* name) {
    SkinLayers* sl = layers_ready(m);
    if (!sl) return -1;
    int at = sl->active + 1;
    char nm[TL_VGROUP_NAME_LEN];
    layer_unique_name(sl, -1, name, nm, sizeof nm);
    float** w = calloc(sl->group_count ? (size_t)sl->group_count : 1, sizeof *w);
    if (!w) return -1;
    if (!layer_insert(sl, at)) {
        free(w);
        return -1;
    }
    SkinLayer* l = &sl->layers[at];
    memcpy(l->name, nm, sizeof l->name);
    l->enabled = true, l->opacity = 1.0f, l->w = w;
    sl->active = at;
    touch(sl);
    return at;
}

bool skin_layer_remove(Mesh* m, int layer) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count || sl->count <= 1) return false;
    layer_free(&sl->layers[layer], sl->group_count);
    memmove(sl->layers + layer, sl->layers + layer + 1, sizeof *sl->layers * (size_t)(sl->count - layer - 1));
    sl->count--;
    if (sl->active > layer || sl->active >= sl->count) sl->active--;
    if (sl->active < 0) sl->active = 0;
    touch(sl);
    skin_layers_compose(m);
    return true;
}

int skin_layer_duplicate(Mesh* m, int layer) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count) return -1;
    SkinLayer c;
    if (!layer_copy(&c, &sl->layers[layer], sl->group_count, sl->vert_count)) {
        layer_free(&c, sl->group_count);
        return -1;
    }
    if (!layer_insert(sl, layer + 1)) {
        layer_free(&c, sl->group_count);
        return -1;
    }
    layer_unique_name(sl, layer + 1, sl->layers[layer].name, c.name, sizeof c.name);
    sl->layers[layer + 1] = c;
    sl->active = layer + 1;
    touch(sl);
    skin_layers_compose(m);
    return layer + 1;
}

bool skin_layer_move(Mesh* m, int layer, int dir) {
    SkinLayers* sl = layers_ready(m);
    int to = layer + (dir > 0 ? 1 : -1);
    if (!sl || layer < 0 || layer >= sl->count || to < 0 || to >= sl->count) return false;
    SkinLayer t = sl->layers[layer];
    sl->layers[layer] = sl->layers[to];
    sl->layers[to] = t;
    if (sl->active == layer) sl->active = to;
    else if (sl->active == to) sl->active = layer;
    touch(sl);
    skin_layers_compose(m);
    return true;
}

void skin_layer_set_active(Mesh* m, int layer) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count || sl->active == layer) return;
    sl->active = layer;
    touch(sl);
}

void skin_layer_set_opacity(Mesh* m, int layer, float opacity) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count) return;
    sl->layers[layer].opacity = clampf(opacity, 0.0f, 1.0f);
    touch(sl);
    skin_layers_compose(m);
}

void skin_layer_set_enabled(Mesh* m, int layer, bool enabled) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count) return;
    sl->layers[layer].enabled = enabled;
    touch(sl);
    skin_layers_compose(m);
}

void skin_layer_rename(Mesh* m, int layer, const char* name) {
    SkinLayers* sl = m->skl;
    if (!sl || layer < 0 || layer >= sl->count) return;
    char nm[TL_VGROUP_NAME_LEN];
    layer_unique_name(sl, layer, name, nm, sizeof nm);
    memcpy(sl->layers[layer].name, nm, sizeof nm);
    touch(sl);
}

void skin_layer_mask_from_group(Mesh* m, int layer, int group) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count || group < 0 || group >= m->vgroup_count) return;
    float* mk = dup_floats(m->vgroups[group].w, m->vert_count);
    if (!mk) return;
    free(sl->layers[layer].mask);
    sl->layers[layer].mask = mk;
    touch(sl);
    skin_layers_compose(m);
}

void skin_layer_mask_from_selection(Mesh* m, int layer) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count) return;
    float* mk = malloc(sizeof *mk * (m->vert_count ? m->vert_count : 1));
    if (!mk) return;
    for (uint32_t v = 0; v < m->vert_count; v++) mk[v] = m->vsel[v] ? 1.0f : 0.0f;
    free(sl->layers[layer].mask);
    sl->layers[layer].mask = mk;
    touch(sl);
    skin_layers_compose(m);
}

void skin_layer_mask_clear(Mesh* m, int layer) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count || !sl->layers[layer].mask) return;
    free(sl->layers[layer].mask);
    sl->layers[layer].mask = NULL;
    touch(sl);
    skin_layers_compose(m);
}

float skin_layer_weight(const Mesh* m, int layer, int group, uint32_t vert) {
    const SkinLayers* sl = m->skl;
    if (!sl || layer < 0 || layer >= sl->count || group < 0 || group >= sl->group_count || vert >= sl->vert_count) return 0.0f;
    if (sl->editing && layer == sl->active) return mesh_weight(m, group, vert);
    const float* w = sl->layers[layer].w[group];
    return w ? w[vert] : 0.0f;
}

bool skin_layer_set_weight(Mesh* m, int layer, int group, uint32_t vert, float w) {
    SkinLayers* sl = layers_ready(m);
    if (!sl || layer < 0 || layer >= sl->count || group < 0 || group >= sl->group_count || vert >= sl->vert_count) return false;
    SkinLayer* l = &sl->layers[layer];
    if (!l->w[group]) {
        if (w <= 0.0f) return true;
        l->w[group] = calloc(sl->vert_count ? sl->vert_count : 1, sizeof(float));
        if (!l->w[group]) return false;
    }
    l->w[group][vert] = clampf(w, 0.0f, 1.0f);
    touch(sl);
    return true;
}

void skin_layers_compose(Mesh* m) {
    SkinLayers* sl = m->skl;
    if (!sl || !sl->count || sl->editing) return;
    if (!skin_sync(m) || !sl->count) return;
    uint32_t nv = m->vert_count;
    int ng = m->vgroup_count;
    float* room = malloc(sizeof *room * (nv ? nv : 1));
    float* sum = malloc(sizeof *sum * (nv ? nv : 1));
    if (!room || !sum) {
        free(room), free(sum);
        return;
    }
    for (uint32_t v = 0; v < nv; v++) room[v] = 1.0f;
    for (int g = 0; g < ng; g++) memset(m->vgroups[g].w, 0, sizeof(float) * nv);
    for (int i = sl->count - 1; i >= 0; i--) {
        const SkinLayer* l = &sl->layers[i];
        if (!l->enabled || l->opacity <= 0.0f) continue;
        memset(sum, 0, sizeof *sum * nv);
        bool any = false;
        for (int g = 0; g < ng; g++) {
            const float* w = l->w[g];
            if (!w) continue;
            any = true;
            for (uint32_t v = 0; v < nv; v++) sum[v] += w[v];
        }
        if (!any) continue;
        for (uint32_t v = 0; v < nv; v++) { // sum becomes the factor of the layer's weights at the vertex
            float s = sum[v];
            if (s <= 0.0f || room[v] <= 0.0f) {
                sum[v] = 0.0f;
                continue;
            }
            float a = l->opacity * (l->mask ? clampf(l->mask[v], 0.0f, 1.0f) : 1.0f) * room[v];
            float cover = s > 1.0f ? 1.0f : s;
            sum[v] = s > 1.0f ? a / s : a;
            room[v] -= a * cover;
        }
        for (int g = 0; g < ng; g++) {
            const float* w = l->w[g];
            if (!w) continue;
            float* out = m->vgroups[g].w;
            for (uint32_t v = 0; v < nv; v++) out[v] += w[v] * sum[v];
        }
    }
    for (int g = 0; g < ng; g++) {
        float* out = m->vgroups[g].w;
        for (uint32_t v = 0; v < nv; v++) out[v] = out[v] < 1e-7f ? 0.0f : out[v] > 1.0f ? 1.0f : out[v];
    }
    free(room), free(sum);
    mesh_weights_changed(m);
}

void skin_edit_begin(Mesh* m) {
    SkinLayers* sl = m->skl;
    if (!sl || !sl->count || sl->editing) return;
    if (!skin_sync(m) || !sl->count) return;
    const SkinLayer* l = &sl->layers[sl->active];
    for (int g = 0; g < m->vgroup_count; g++) {
        if (l->w[g]) memcpy(m->vgroups[g].w, l->w[g], sizeof(float) * m->vert_count);
        else memset(m->vgroups[g].w, 0, sizeof(float) * m->vert_count);
    }
    sl->editing = true;
    mesh_weights_changed(m);
}

void skin_edit_end(Mesh* m) {
    SkinLayers* sl = m->skl;
    if (!sl || !sl->count || !sl->editing) return;
    sl->editing = false;
    if (!skin_sync(m) || !sl->count) return; // the tool changed the vertex count: the groups are the base layer now
    SkinLayer* l = &sl->layers[sl->active];
    for (int g = 0; g < m->vgroup_count; g++) {
        const float* src = m->vgroups[g].w;
        bool any = false;
        for (uint32_t v = 0; v < m->vert_count && !any; v++) any = src[v] > 0.0f;
        if (!any) {
            free(l->w[g]);
            l->w[g] = NULL;
            continue;
        }
        if (!l->w[g]) l->w[g] = malloc(sizeof(float) * m->vert_count);
        if (l->w[g]) memcpy(l->w[g], src, sizeof(float) * m->vert_count);
    }
    touch(sl);
    skin_layers_compose(m);
}

// --- Copy and transfer -------------------------------------------------------------------------------------------

uint32_t skin_copy_vertex_weights(Mesh* m, uint32_t from) {
    if (from >= m->vert_count) return 0;
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (v == from || !m->vsel[v]) continue;
        bool changed = false;
        for (int g = 0; g < m->vgroup_count; g++) {
            if (skin_group_locked(m, g)) continue;
            float w = m->vgroups[g].w[from];
            if (m->vgroups[g].w[v] != w) m->vgroups[g].w[v] = w, changed = true;
        }
        n += changed ? 1 : 0;
    }
    if (n) mesh_weights_changed(m);
    return n;
}

// Closest point of triangle abc to p (Ericson, Real-Time Collision Detection 5.1.5), with its barycentric weights
static vec3 tri_closest(vec3 p, vec3 a, vec3 b, vec3 c, float bw[3]) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0.0f && d2 <= 0.0f) return bw[0] = 1, bw[1] = 0, bw[2] = 0, a;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0.0f && d4 <= d3) return bw[0] = 0, bw[1] = 1, bw[2] = 0, b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0.0f && d1 >= 0.0f && d3 <= 0.0f) {
        float t = d1 / (d1 - d3);
        return bw[0] = 1 - t, bw[1] = t, bw[2] = 0, v3_add(a, v3_scale(ab, t));
    }
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0.0f && d5 <= d6) return bw[0] = 0, bw[1] = 0, bw[2] = 1, c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0.0f && d2 >= 0.0f && d6 <= 0.0f) {
        float t = d2 / (d2 - d6);
        return bw[0] = 1 - t, bw[1] = 0, bw[2] = t, v3_add(a, v3_scale(ac, t));
    }
    float va = d3 * d6 - d5 * d4;
    if (va <= 0.0f && (d4 - d3) >= 0.0f && (d5 - d6) >= 0.0f) {
        float t = (d4 - d3) / ((d4 - d3) + (d5 - d6));
        return bw[0] = 0, bw[1] = 1 - t, bw[2] = t, v3_add(b, v3_scale(v3_sub(c, b), t));
    }
    float den = 1.0f / (va + vb + vc);
    float v = vb * den, w = vc * den;
    bw[0] = 1 - v - w, bw[1] = v, bw[2] = w;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

typedef struct TriGrid {
    vec3 lo;
    float cell;
    int n[3];
    uint32_t* start; // cells + 1
    uint32_t* item;  // triangle indices
} TriGrid;

static int grid_coord(const TriGrid* g, float x, int axis) {
    float lo = axis == 0 ? g->lo.x : axis == 1 ? g->lo.y : g->lo.z;
    int c = (int)floorf((x - lo) / g->cell);
    return c < 0 ? 0 : c >= g->n[axis] ? g->n[axis] - 1 : c;
}

uint32_t skin_transfer_weights(const Mesh* src, mat4 src_to_dst, Mesh* dst, bool only_selected, float max_dist) {
    if (!src->vert_count || !src->face_count || !dst->vert_count || !src->vgroup_count) return 0;
    // src's triangles (fans) in dst's space
    uint32_t nt = 0;
    for (uint32_t f = 0; f < src->face_count; f++) nt += src->face_size[f] >= 3 ? src->face_size[f] - 2 : 0;
    vec3* p = malloc(sizeof *p * src->vert_count);
    uint32_t (*tri)[3] = malloc(sizeof *tri * (nt ? nt : 1));
    if (!p || !tri || !nt) {
        free(p), free(tri);
        return 0;
    }
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t v = 0; v < src->vert_count; v++) {
        p[v] = mat4_mul_point(src_to_dst, src->co[v]);
        lo.x = fminf(lo.x, p[v].x), lo.y = fminf(lo.y, p[v].y), lo.z = fminf(lo.z, p[v].z);
        hi.x = fmaxf(hi.x, p[v].x), hi.y = fmaxf(hi.y, p[v].y), hi.z = fmaxf(hi.z, p[v].z);
    }
    nt = 0;
    for (uint32_t f = 0; f < src->face_count; f++) {
        const uint32_t* l = src->loops + src->face_start[f];
        for (uint32_t k = 2; k < src->face_size[f]; k++) tri[nt][0] = l[0], tri[nt][1] = l[k - 1], tri[nt][2] = l[k], nt++;
    }
    TriGrid g;
    g.lo = lo;
    float ext = fmaxf(hi.x - lo.x, fmaxf(hi.y - lo.y, hi.z - lo.z));
    float want = cbrtf((float)nt);
    g.cell = ext > 0.0f ? ext / fmaxf(1.0f, fminf(want, 128.0f)) : 1.0f;
    g.n[0] = (int)((hi.x - lo.x) / g.cell) + 1, g.n[1] = (int)((hi.y - lo.y) / g.cell) + 1, g.n[2] = (int)((hi.z - lo.z) / g.cell) + 1;
    size_t cells = (size_t)g.n[0] * (size_t)g.n[1] * (size_t)g.n[2];
    g.start = calloc(cells + 1, sizeof *g.start);
    g.item = NULL;
    uint32_t done = 0;
    if (g.start) {
        for (int pass = 0; pass < 2; pass++) { // count, then fill
            for (uint32_t t = 0; t < nt; t++) {
                int c0[3], c1[3];
                for (int ax = 0; ax < 3; ax++) {
                    float a = ax == 0 ? p[tri[t][0]].x : ax == 1 ? p[tri[t][0]].y : p[tri[t][0]].z;
                    float b = ax == 0 ? p[tri[t][1]].x : ax == 1 ? p[tri[t][1]].y : p[tri[t][1]].z;
                    float c = ax == 0 ? p[tri[t][2]].x : ax == 1 ? p[tri[t][2]].y : p[tri[t][2]].z;
                    c0[ax] = grid_coord(&g, fminf(a, fminf(b, c)), ax);
                    c1[ax] = grid_coord(&g, fmaxf(a, fmaxf(b, c)), ax);
                }
                for (int z = c0[2]; z <= c1[2]; z++)
                    for (int y = c0[1]; y <= c1[1]; y++)
                        for (int x = c0[0]; x <= c1[0]; x++) {
                            size_t ci = ((size_t)z * (size_t)g.n[1] + (size_t)y) * (size_t)g.n[0] + (size_t)x;
                            if (pass == 0) g.start[ci + 1]++;
                            else g.item[g.start[ci]++] = t;
                        }
            }
            if (pass == 0) {
                for (size_t c = 0; c < cells; c++) g.start[c + 1] += g.start[c];
                g.item = malloc(sizeof *g.item * (g.start[cells] ? g.start[cells] : 1));
                if (!g.item) break;
            } else {
                for (size_t c = cells; c > 0; c--) g.start[c] = g.start[c - 1];
                g.start[0] = 0;
            }
        }
    }
    // dst's groups for src's (by name); the locked ones are left alone
    int* map = malloc(sizeof *map * (size_t)src->vgroup_count);
    if (g.start && g.item && map) {
        for (int sg = 0; sg < src->vgroup_count; sg++) {
            int dg = mesh_vgroup_find(dst, src->vgroups[sg].name);
            if (dg < 0) {
                int keep = dst->vgroup_active;
                dg = mesh_vgroup_add(dst, src->vgroups[sg].name);
                if (dst->vgroup_count > 1) dst->vgroup_active = keep;
            }
            map[sg] = dg >= 0 && !skin_group_locked(dst, dg) ? dg : -1;
        }
        int maxr = g.n[0] > g.n[1] ? g.n[0] : g.n[1];
        if (g.n[2] > maxr) maxr = g.n[2];
        for (uint32_t v = 0; v < dst->vert_count; v++) {
            if (only_selected && !dst->vsel[v]) continue;
            vec3 q = dst->co[v];
            int c[3] = { grid_coord(&g, q.x, 0), grid_coord(&g, q.y, 1), grid_coord(&g, q.z, 2) };
            // how far outside the grid the point is: the rings start counting from the clamped cell
            float out = 0.0f;
            {
                float dx = fmaxf(fmaxf(g.lo.x - q.x, q.x - hi.x), 0.0f), dy = fmaxf(fmaxf(g.lo.y - q.y, q.y - hi.y), 0.0f),
                      dz = fmaxf(fmaxf(g.lo.z - q.z, q.z - hi.z), 0.0f);
                out = sqrtf(dx * dx + dy * dy + dz * dz);
            }
            float best = 1e30f, bw[3] = { 1, 0, 0 };
            uint32_t bt = UINT32_MAX;
            for (int r = 0; r <= maxr; r++) {
                if (bt != UINT32_MAX && sqrtf(best) <= out + (float)(r - 1) * g.cell) break; // nothing closer further out
                for (int z = c[2] - r; z <= c[2] + r; z++) {
                    if (z < 0 || z >= g.n[2]) continue;
                    for (int y = c[1] - r; y <= c[1] + r; y++) {
                        if (y < 0 || y >= g.n[1]) continue;
                        bool edge_zy = z == c[2] - r || z == c[2] + r || y == c[1] - r || y == c[1] + r;
                        for (int x = c[0] - r; x <= c[0] + r; x += (edge_zy || r == 0) ? 1 : 2 * r) { // the shell of the cube only
                            if (x < 0 || x >= g.n[0]) continue;
                            size_t ci = ((size_t)z * (size_t)g.n[1] + (size_t)y) * (size_t)g.n[0] + (size_t)x;
                            for (uint32_t k = g.start[ci]; k < g.start[ci + 1]; k++) {
                                uint32_t t = g.item[k];
                                float w3[3];
                                vec3 cp = tri_closest(q, p[tri[t][0]], p[tri[t][1]], p[tri[t][2]], w3);
                                vec3 d = v3_sub(q, cp);
                                float d2 = v3_dot(d, d);
                                if (d2 < best) best = d2, bt = t, bw[0] = w3[0], bw[1] = w3[1], bw[2] = w3[2];
                            }
                        }
                    }
                }
            }
            if (bt == UINT32_MAX || (max_dist > 0.0f && sqrtf(best) > max_dist)) continue;
            for (int sg = 0; sg < src->vgroup_count; sg++) {
                if (map[sg] < 0) continue;
                const float* sw = src->vgroups[sg].w;
                float w = sw[tri[bt][0]] * bw[0] + sw[tri[bt][1]] * bw[1] + sw[tri[bt][2]] * bw[2];
                dst->vgroups[map[sg]].w[v] = clampf(w, 0.0f, 1.0f);
            }
            done++;
        }
        if (done) mesh_weights_changed(dst);
    }
    free(map), free(g.start), free(g.item), free(p), free(tri);
    return done;
}

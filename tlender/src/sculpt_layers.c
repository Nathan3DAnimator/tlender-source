// Sculpt layers (plan item I30): see sculpt_layers.h.
#include "sculpt_layers.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "sculpt.h"

static void layers_free(SculptLayers* l) {
    if (!l) return;
    for (int i = 0; i < l->count; i++) free(l->items[i].d);
    free(l->items);
    free(l->rec_base);
    free(l);
}

SculptLayers* sculpt_layers_ref(SculptLayers* l) {
    if (l) l->refs++;
    return l;
}

void sculpt_layers_unref(SculptLayers* l) {
    if (l && --l->refs <= 0) layers_free(l);
}

const SculptLayers* sculpt_layers_get(const Mesh* m) {
    const SculptLayers* l = m && m->sd ? m->sd->layers : NULL;
    return l && l->verts == m->vert_count && l->rec_base ? l : NULL;
}

float sculpt_layer_factor(const SculptLayer* l) { return l->enabled ? l->weight : 0.0f; }

static vec3* dup_vec(const vec3* p, uint32_t n) {
    vec3* q = malloc(sizeof *q * (n ? n : 1));
    if (q && p && n) memcpy(q, p, sizeof *q * n);
    return q;
}

static SculptLayers* layers_clone(const SculptLayers* l) {
    SculptLayers* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    *c = *l;
    c->refs = 1;
    c->items = calloc((size_t)(l->count ? l->count : 1), sizeof *c->items);
    c->rec_base = dup_vec(l->rec_base, l->verts);
    c->count = 0;
    if (!c->items || !c->rec_base) {
        layers_free(c);
        return NULL;
    }
    for (int i = 0; i < l->count; i++) {
        c->items[i] = l->items[i];
        c->items[i].d = dup_vec(l->items[i].d, l->verts);
        c->count = i + 1;
        if (!c->items[i].d) {
            layers_free(c);
            return NULL;
        }
    }
    return c;
}

// The mesh's layers, its own (copied when an undo step shares them), fitting its vertices; NULL when stale or no memory.
static SculptLayers* layers_own(Mesh* m) {
    if (!sculpt_layers_get(m)) return NULL;
    SculptLayers* l = m->sd->layers;
    if (l->refs > 1) {
        SculptLayers* c = layers_clone(l);
        if (!c) return NULL;
        sculpt_layers_unref(l);
        m->sd->layers = c;
        l = c;
    }
    return l;
}

// The pending strokes into the recording layer, and the base moved to now
static void fold(Mesh* m, SculptLayers* l) {
    if (l->recording && l->active >= 0 && l->active < l->count) {
        SculptLayer* a = &l->items[l->active];
        float f = sculpt_layer_factor(a);
        if (f != 0.0f) {
            float inv = 1.0f / f;
            for (uint32_t v = 0; v < l->verts; v++) a->d[v] = v3_add(a->d[v], v3_scale(v3_sub(m->co[v], l->rec_base[v]), inv));
        }
    }
    memcpy(l->rec_base, m->co, sizeof *m->co * l->verts);
}

bool sculpt_layers_fold(Mesh* m) {
    SculptLayers* l = layers_own(m);
    if (!l) return false;
    fold(m, l);
    m->sd->revision++;
    return true;
}

// Mesh.co moved by df times the layer's displacement (the base follows: nothing becomes pending)
static void shift(Mesh* m, SculptLayers* l, int i, float df) {
    if (df == 0.0f) return;
    const vec3* d = l->items[i].d;
    for (uint32_t v = 0; v < l->verts; v++) {
        m->co[v] = v3_add(m->co[v], v3_scale(d[v], df));
        l->rec_base[v] = m->co[v];
    }
    mesh_update_positions(m);
}

SculptLayers* sculpt_layers_new(uint32_t verts) {
    SculptLayers* l = calloc(1, sizeof *l);
    if (!l) return NULL;
    l->refs = 1;
    l->verts = verts;
    l->active = -1;
    return l;
}

SculptLayer* sculpt_layers_append(SculptLayers* l, const char* name, float weight, bool enabled) {
    if (l->count >= SCULPT_LAYERS_MAX) return NULL;
    SculptLayer* items = realloc(l->items, sizeof *items * (size_t)(l->count + 1));
    if (!items) return NULL;
    l->items = items;
    SculptLayer* it = &items[l->count];
    memset(it, 0, sizeof *it);
    it->d = calloc(l->verts ? l->verts : 1, sizeof *it->d);
    if (!it->d) return NULL;
    snprintf(it->name, sizeof it->name, "%s", name && name[0] ? name : "Layer");
    it->weight = weight;
    it->enabled = enabled;
    l->count++;
    return it;
}

bool sculpt_layers_install(Mesh* m, SculptLayers* l, int active, bool recording) {
    MeshSculptData* sd = l && l->verts == m->vert_count ? sculpt_data_get(m) : NULL;
    if (!sd) {
        if (l) layers_free(l);
        return false;
    }
    free(l->rec_base);
    l->rec_base = dup_vec(m->co, m->vert_count);
    if (!l->rec_base) {
        layers_free(l);
        return false;
    }
    l->active = active >= 0 && active < l->count ? active : -1;
    l->recording = recording && l->active >= 0;
    sculpt_layers_unref(sd->layers);
    sd->layers = l;
    sd->revision++;
    return true;
}

int sculpt_layers_add(Mesh* m, const char* name) {
    MeshSculptData* sd = sculpt_data_get(m);
    if (!sd) return -1;
    if (!sculpt_layers_get(m)) { // none yet (or stale ones: they go)
        SculptLayers* l = sculpt_layers_new(m->vert_count);
        if (!l || !sculpt_layers_install(m, l, -1, false)) return -1;
    }
    SculptLayers* l = layers_own(m);
    if (!l) return -1;
    fold(m, l);
    char nm[SCULPT_LAYER_NAME_LEN];
    if (name && name[0]) snprintf(nm, sizeof nm, "%s", name);
    else snprintf(nm, sizeof nm, "Layer %d", l->count + 1);
    if (!sculpt_layers_append(l, nm, 1.0f, true)) return -1;
    l->active = l->count - 1;
    l->recording = true;
    sd->revision++;
    return l->active;
}

static SculptLayers* layer_op(Mesh* m, int layer) {
    SculptLayers* l = layers_own(m);
    if (!l || layer < 0 || layer >= l->count) return NULL;
    fold(m, l);
    return l;
}

bool sculpt_layers_set_weight(Mesh* m, int layer, float weight) {
    SculptLayers* l = layer_op(m, layer);
    if (!l) return false;
    if (weight < -10.0f) weight = -10.0f;
    if (weight > 10.0f) weight = 10.0f;
    SculptLayer* it = &l->items[layer];
    float before = sculpt_layer_factor(it);
    it->weight = weight;
    shift(m, l, layer, sculpt_layer_factor(it) - before);
    m->sd->revision++;
    return true;
}

bool sculpt_layers_set_enabled(Mesh* m, int layer, bool on) {
    SculptLayers* l = layer_op(m, layer);
    if (!l) return false;
    SculptLayer* it = &l->items[layer];
    float before = sculpt_layer_factor(it);
    it->enabled = on;
    shift(m, l, layer, sculpt_layer_factor(it) - before);
    m->sd->revision++;
    return true;
}

bool sculpt_layers_set_active(Mesh* m, int layer, bool recording) {
    SculptLayers* l = layers_own(m);
    if (!l || layer < -1 || layer >= l->count) return false;
    fold(m, l);
    l->active = layer;
    l->recording = recording && layer >= 0;
    m->sd->revision++;
    return true;
}

bool sculpt_layers_rename(Mesh* m, int layer, const char* name) {
    SculptLayers* l = layers_own(m);
    if (!l || layer < 0 || layer >= l->count || !name || !name[0]) return false;
    snprintf(l->items[layer].name, sizeof l->items[layer].name, "%s", name);
    m->sd->revision++;
    return true;
}

static void drop(SculptLayers* l, int layer) {
    free(l->items[layer].d);
    memmove(&l->items[layer], &l->items[layer + 1], sizeof *l->items * (size_t)(l->count - layer - 1));
    l->count--;
    if (l->active == layer) l->active = -1, l->recording = false;
    else if (l->active > layer) l->active--;
}

bool sculpt_layers_remove(Mesh* m, int layer) {
    SculptLayers* l = layer_op(m, layer);
    if (!l) return false;
    shift(m, l, layer, -sculpt_layer_factor(&l->items[layer]));
    drop(l, layer);
    m->sd->revision++;
    return true;
}

bool sculpt_layers_bake(Mesh* m, int layer) {
    SculptLayers* l = layer_op(m, layer);
    if (!l) return false;
    drop(l, layer); // its shape is in Mesh.co already
    m->sd->revision++;
    return true;
}

void sculpt_layers_remap(Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count) {
    MeshSculptData* sd = m->sd;
    SculptLayers* l = sd ? sd->layers : NULL;
    if (!l || l->verts != old_count || !l->rec_base) return;
    if (l->refs > 1) { // an undo step keeps the old order
        SculptLayers* c = layers_clone(l);
        if (!c) return;
        sculpt_layers_unref(l);
        sd->layers = l = c;
    }
    vec3* arrays[SCULPT_LAYERS_MAX + 1];
    int na = 0;
    arrays[na++] = l->rec_base;
    for (int i = 0; i < l->count; i++) arrays[na++] = l->items[i].d;
    for (int k = 0; k < na; k++) {
        vec3* t = calloc(new_count ? new_count : 1, sizeof *t);
        if (!t) {
            l->verts = 0; // stale
            return;
        }
        for (uint32_t v = 0; v < old_count; v++)
            if (remap[v] != UINT32_MAX && remap[v] < new_count) t[remap[v]] = arrays[k][v];
        free(arrays[k]);
        if (k == 0) l->rec_base = t;
        else l->items[k - 1].d = t;
    }
    l->verts = new_count;
}

void sculpt_layers_vert_added(Mesh* m) {
    MeshSculptData* sd = m->sd;
    SculptLayers* l = sd ? sd->layers : NULL;
    if (!l || l->verts + 1 != m->vert_count || !l->rec_base) return;
    // a remap to a larger count keeps every vertex and leaves the new one at zero displacement
    uint32_t* remap = malloc(sizeof *remap * (l->verts ? l->verts : 1));
    if (!remap) return;
    for (uint32_t v = 0; v < l->verts; v++) remap[v] = v;
    uint32_t old = l->verts;
    sculpt_layers_remap(m, remap, old, old + 1);
    free(remap);
    l = sd->layers;
    if (l && l->verts == m->vert_count) l->rec_base[old] = m->co[old];
}

void sculpt_layers_write(const Mesh* m, int file_mesh, void* file) {
    const SculptLayers* l = sculpt_layers_get(m);
    if (!l || !l->count) return;
    FILE* f = file;
    fprintf(f, "slayers %d %d %d %d %u\n", file_mesh, l->count, l->active, l->recording ? 1 : 0, l->verts);
    for (int i = 0; i < l->count; i++) {
        const SculptLayer* it = &l->items[i];
        // the pending strokes of the recording layer, folded on the way out
        float inv = 0.0f;
        if (l->recording && l->active == i && sculpt_layer_factor(it) != 0.0f) inv = 1.0f / sculpt_layer_factor(it);
        uint32_t n = 0;
        for (uint32_t v = 0; v < l->verts; v++) {
            vec3 d = inv != 0.0f ? v3_add(it->d[v], v3_scale(v3_sub(m->co[v], l->rec_base[v]), inv)) : it->d[v];
            n += d.x != 0.0f || d.y != 0.0f || d.z != 0.0f;
        }
        char name[SCULPT_LAYER_NAME_LEN];
        snprintf(name, sizeof name, "%s", it->name);
        for (char* c = name; *c; c++)
            if (*c == '\n' || *c == '\r') *c = ' ';
        fprintf(f, "sl %.9g %d %s\nsld %u", it->weight, it->enabled ? 1 : 0, name, n);
        for (uint32_t v = 0; v < l->verts; v++) {
            vec3 d = inv != 0.0f ? v3_add(it->d[v], v3_scale(v3_sub(m->co[v], l->rec_base[v]), inv)) : it->d[v];
            if (d.x != 0.0f || d.y != 0.0f || d.z != 0.0f) fprintf(f, " %u %.9g %.9g %.9g", v, d.x, d.y, d.z);
        }
        fprintf(f, "\n");
    }
}

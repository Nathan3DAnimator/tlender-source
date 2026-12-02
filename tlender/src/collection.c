#include "collection.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "scene.h"

static bool grow(void** p, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int c = *cap ? *cap * 2 : 8;
    while (c < need) c *= 2;
    void* q = realloc(*p, elem * (size_t)c);
    if (!q) return false;
    *p = q;
    *cap = c;
    return true;
}

void colls_free(SceneCollections* c) {
    free(c->items);
    free(c->links);
    memset(c, 0, sizeof *c);
}

bool colls_copy(SceneCollections* dst, const SceneCollections* src) {
    memset(dst, 0, sizeof *dst);
    if (src->count) {
        dst->items = malloc(sizeof *dst->items * (size_t)src->count);
        if (!dst->items) return false;
        memcpy(dst->items, src->items, sizeof *dst->items * (size_t)src->count);
    }
    if (src->link_count) {
        dst->links = malloc(sizeof *dst->links * (size_t)src->link_count);
        if (!dst->links) {
            free(dst->items);
            memset(dst, 0, sizeof *dst);
            return false;
        }
        memcpy(dst->links, src->links, sizeof *dst->links * (size_t)src->link_count);
    }
    dst->count = dst->cap = src->count;
    dst->link_count = dst->link_cap = src->link_count;
    dst->active = src->active;
    dst->revision = src->revision + 1;
    return true;
}

static void coll_defaults(Collection* c, const char* name, int parent) {
    memset(c, 0, sizeof *c);
    snprintf(c->name, sizeof c->name, "%s", name);
    c->parent = parent;
    c->color = COLL_COLOR_NONE;
    c->expanded = true;
}

bool scene_colls_ensure(Scene* s) {
    SceneCollections* c = &s->colls;
    if (c->count > 0) return true;
    if (!grow((void**)&c->items, &c->cap, 1, sizeof *c->items)) return false;
    coll_defaults(&c->items[0], "Scene Collection", -1);
    c->count = 1;
    c->active = 0;
    c->revision++;
    return true;
}

bool scene_colls_default(Scene* s) {
    if (!scene_colls_ensure(s)) return false;
    int k = scene_coll_new(s, 0, "Collection");
    if (k < 0) return false;
    for (int i = 0; i < s->object_count; i++) scene_coll_move_object(s, i, k);
    s->colls.active = k;
    return true;
}

static bool name_used(const SceneCollections* c, const char* name, int skip) {
    for (int i = 1; i < c->count; i++)
        if (i != skip && strcmp(c->items[i].name, name) == 0) return true;
    return false;
}

// "name", else the lowest free "name.NNN" (Blender's unique names), the base without a ".NNN" of its own
static void unique_name(const SceneCollections* c, const char* base, char* out, int skip) {
    char stem[TL_COLL_NAME_LEN];
    snprintf(stem, sizeof stem, "%s", base && base[0] ? base : "Collection");
    snprintf(out, TL_COLL_NAME_LEN, "%s", stem);
    if (!name_used(c, out, skip)) return;
    size_t len = strlen(stem);
    if (len > 4 && stem[len - 4] == '.' && stem[len - 3] >= '0' && stem[len - 3] <= '9' && stem[len - 2] >= '0' &&
        stem[len - 1] >= '0')
        stem[len - 4] = 0;
    for (int k = 1; k < 100000; k++) {
        snprintf(out, TL_COLL_NAME_LEN, "%.55s.%03d", stem, k);
        if (!name_used(c, out, skip)) return;
    }
}

int scene_coll_new(Scene* s, int parent, const char* base) {
    if (!scene_colls_ensure(s)) return -1;
    SceneCollections* c = &s->colls;
    if (parent < 0 || parent >= c->count) parent = 0;
    if (!grow((void**)&c->items, &c->cap, c->count + 1, sizeof *c->items)) return -1;
    char name[TL_COLL_NAME_LEN];
    unique_name(c, base, name, -1);
    coll_defaults(&c->items[c->count], name, parent);
    c->revision++;
    return c->count++;
}

const char* scene_coll_name(const Scene* s, int c) { return c >= 0 && c < s->colls.count ? s->colls.items[c].name : ""; }

int scene_coll_find(const Scene* s, const char* name) {
    if (!name || !name[0]) return -1;
    for (int i = 0; i < s->colls.count; i++)
        if (strcmp(s->colls.items[i].name, name) == 0) return i;
    return -1;
}

void scene_coll_rename(Scene* s, int c, const char* name) {
    if (c <= 0 || c >= s->colls.count || !name || !name[0]) return;
    char old[TL_COLL_NAME_LEN], out[TL_COLL_NAME_LEN];
    memcpy(old, s->colls.items[c].name, sizeof old);
    unique_name(&s->colls, name, out, c);
    memcpy(s->colls.items[c].name, out, sizeof out);
    // hair names its instanced collection
    for (int i = 0; i < s->hair_cap; i++) {
        Hair* h = &s->hairs[i];
        if (h->used && strcmp(h->inst_collection, old) == 0) snprintf(h->inst_collection, sizeof h->inst_collection, "%s", out);
    }
    s->colls.revision++;
}

bool scene_coll_is_ancestor(const Scene* s, int ancestor, int c) {
    for (int d = 0; c >= 0 && c < s->colls.count && d < TL_COLL_MAX_DEPTH * 4; d++) {
        if (c == ancestor) return true;
        c = s->colls.items[c].parent;
    }
    return false;
}

int scene_coll_depth(const Scene* s, int c) {
    int d = 0;
    while (c > 0 && c < s->colls.count && d < TL_COLL_MAX_DEPTH * 4) {
        c = s->colls.items[c].parent;
        d++;
    }
    return d;
}

int scene_coll_children(const Scene* s, int c, int* out, int cap) {
    int n = 0;
    for (int i = 1; i < s->colls.count; i++)
        if (s->colls.items[i].parent == c) {
            if (out && n < cap) out[n] = i;
            n++;
        }
    return n;
}

// Moves item from index `from` to index `to` (the others shift), remapping every index.
static void move_item(Scene* s, int from, int to) {
    SceneCollections* c = &s->colls;
    if (from == to || from <= 0 || to <= 0 || from >= c->count || to >= c->count) return;
    int n = c->count;
    int* remap = malloc(sizeof *remap * (size_t)n);
    if (!remap) return;
    for (int i = 0; i < n; i++) remap[i] = i;
    Collection moved = c->items[from];
    if (from < to) {
        for (int i = from; i < to; i++) c->items[i] = c->items[i + 1];
        for (int i = from + 1; i <= to; i++) remap[i] = i - 1;
    } else {
        for (int i = from; i > to; i--) c->items[i] = c->items[i - 1];
        for (int i = to; i < from; i++) remap[i] = i + 1;
    }
    remap[from] = to;
    c->items[to] = moved;
    for (int i = 0; i < n; i++)
        if (c->items[i].parent >= 0) c->items[i].parent = remap[c->items[i].parent];
    scene_colls_removed(s, remap, n); // the same upkeep as a removal (nothing is -1 here)
    free(remap);
}

bool scene_coll_move(Scene* s, int c, int parent, int before) {
    SceneCollections* cs = &s->colls;
    if (c <= 0 || c >= cs->count || parent < 0 || parent >= cs->count) return false;
    if (scene_coll_is_ancestor(s, c, parent)) return false; // into itself or its own child
    if (before == c) return true;
    cs->items[c].parent = parent;
    // its place in the array: right before `before`, else after the last of its new siblings (or the parent)
    int target;
    if (before > 0 && before < cs->count && cs->items[before].parent == parent) {
        target = before > c ? before - 1 : before;
    } else {
        int last = parent;
        for (int i = 1; i < cs->count; i++)
            if (i != c && scene_coll_is_ancestor(s, parent, i) && i > last) last = i;
        target = last >= c ? last : last + 1;
        if (target >= cs->count) target = cs->count - 1;
    }
    if (target < 1) target = 1;
    move_item(s, c, target);
    cs->revision++;
    scene_colls_update(s);
    return true;
}

void scene_colls_removed(Scene* s, const int* remap, int old_count) {
    SceneCollections* c = &s->colls;
#define MAP(x) ((x) >= 0 && (x) < old_count ? remap[(x)] : -1)
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (o->instance_collection >= 0) o->instance_collection = MAP(o->instance_collection);
        if (o->instance_collection < 0 && o->instance_type == OBJ_INSTANCE_COLLECTION) o->instance_type = OBJ_INSTANCE_NONE;
    }
    for (int i = 0; i < s->particles.settings_cap; i++) {
        ParticleSettings* ps = &s->particles.settings[i];
        if (ps->instance_collection >= 0) ps->instance_collection = MAP(ps->instance_collection);
    }
    lighting_colls_removed(s, remap, old_count); // the emitters' receivers and blockers (light linking)
    c->active = MAP(c->active);
    if (c->active < 0) c->active = 0;
    int w = 0;
    for (int i = 0; i < c->link_count; i++) {
        CollLink l = c->links[i];
        l.collection = MAP(l.collection);
        if (l.collection < 0) continue;
        c->links[w++] = l;
    }
    c->link_count = w;
#undef MAP
}

void scene_coll_remove(Scene* s, int k) {
    SceneCollections* c = &s->colls;
    if (k <= 0 || k >= c->count) return;
    int parent = c->items[k].parent;
    // its objects go to the parent (unless they are in another collection), its children too
    for (int i = 0; i < s->object_count; i++) {
        if (!scene_coll_has(s, k, i)) continue;
        int in_other = 0;
        for (int l = 0; l < c->link_count; l++)
            if (c->links[l].object == i && c->links[l].collection != k) in_other++;
        if (!in_other) scene_coll_link(s, parent, i);
    }
    for (int i = 1; i < c->count; i++)
        if (c->items[i].parent == k) c->items[i].parent = parent;
    // hair instancing it by name: none any more
    for (int i = 0; i < s->hair_cap; i++) {
        Hair* h = &s->hairs[i];
        if (h->used && strcmp(h->inst_collection, c->items[k].name) == 0) h->inst_collection[0] = 0;
    }
    int n = c->count;
    int* remap = malloc(sizeof *remap * (size_t)n);
    if (!remap) return;
    for (int i = 0; i < n; i++) remap[i] = i < k ? i : (i == k ? -1 : i - 1);
    memmove(&c->items[k], &c->items[k + 1], sizeof *c->items * (size_t)(n - k - 1));
    c->count--;
    for (int i = 0; i < c->count; i++)
        if (c->items[i].parent >= 0) c->items[i].parent = c->items[i].parent < n ? remap[c->items[i].parent] : 0;
    if (c->active == k) c->active = parent;
    scene_colls_removed(s, remap, n);
    free(remap);
    c->revision++;
    scene_colls_update(s);
}

int scene_coll_select_hierarchy_objects(Scene* s, int k) {
    SceneCollections* c = &s->colls;
    if (k < 0 || k >= c->count) return 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        bool inside = false, outside = false;
        for (int l = 0; l < c->link_count; l++) {
            if (c->links[l].object != i) continue;
            if (scene_coll_is_ancestor(s, k, c->links[l].collection)) inside = true;
            else outside = true;
        }
        s->objects[i].selected = inside && !outside;
        n += s->objects[i].selected;
    }
    return n;
}

// --- Objects -----------------------------------------------------------------------------------------------------------

bool scene_coll_has(const Scene* s, int k, int object) {
    const SceneCollections* c = &s->colls;
    for (int l = 0; l < c->link_count; l++)
        if (c->links[l].object == object && c->links[l].collection == k) return true;
    return false;
}

bool scene_coll_link(Scene* s, int k, int object) {
    if (!scene_colls_ensure(s)) return false;
    SceneCollections* c = &s->colls;
    if (k < 0 || k >= c->count || object < 0 || object >= s->object_count) return false;
    if (scene_coll_has(s, k, object)) return true;
    if (!grow((void**)&c->links, &c->link_cap, c->link_count + 1, sizeof *c->links)) return false;
    c->links[c->link_count++] = (CollLink){ k, object };
    c->revision++;
    return true;
}

void scene_coll_unlink(Scene* s, int k, int object) {
    SceneCollections* c = &s->colls;
    int w = 0;
    for (int l = 0; l < c->link_count; l++)
        if (!(c->links[l].object == object && c->links[l].collection == k)) c->links[w++] = c->links[l];
    if (w != c->link_count) c->revision++;
    c->link_count = w;
}

bool scene_coll_move_object(Scene* s, int object, int k) {
    if (!scene_colls_ensure(s)) return false;
    SceneCollections* c = &s->colls;
    if (k < 0 || k >= c->count || object < 0 || object >= s->object_count) return false;
    int w = 0;
    for (int l = 0; l < c->link_count; l++)
        if (c->links[l].object != object) c->links[w++] = c->links[l];
    c->link_count = w;
    c->revision++;
    return scene_coll_link(s, k, object);
}

static int objects_rec(const Scene* s, int k, bool recursive, int* out, int cap, uint8_t* seen, int n, int depth) {
    const SceneCollections* c = &s->colls;
    for (int l = 0; l < c->link_count; l++) {
        const CollLink* L = &c->links[l];
        if (L->collection != k || L->object < 0 || L->object >= s->object_count) continue;
        if (seen) {
            if (seen[L->object]) continue;
            seen[L->object] = 1;
        }
        if (out && n < cap) out[n] = L->object;
        n++;
    }
    // objects linked to nothing are in the Scene Collection
    if (k == 0) {
        // which objects have a link, in one pass (a scan of the links per object was ~25 ms a frame of the Outliner
        // with 10 000 objects)
        uint8_t* linked = calloc((size_t)(s->object_count ? s->object_count : 1), 1);
        for (int l = 0; linked && l < c->link_count; l++)
            if (c->links[l].object >= 0 && c->links[l].object < s->object_count) linked[c->links[l].object] = 1;
        for (int i = 0; i < s->object_count; i++) {
            bool any = false;
            if (linked) any = linked[i] != 0;
            else for (int l = 0; l < c->link_count && !any; l++) any = c->links[l].object == i;
            if (any || (seen && seen[i])) continue;
            if (seen) seen[i] = 1;
            if (out && n < cap) out[n] = i;
            n++;
        }
        free(linked);
    }
    if (!recursive || depth > TL_COLL_MAX_DEPTH) return n;
    for (int i = 1; i < c->count; i++)
        if (c->items[i].parent == k) n = objects_rec(s, i, true, out, cap, seen, n, depth + 1);
    return n;
}

int scene_coll_objects(const Scene* s, int k, bool recursive, int* out, int cap) {
    if (k < 0 || (k >= s->colls.count && !(k == 0 && s->colls.count == 0))) return 0;
    uint8_t* seen = recursive || k == 0 ? calloc((size_t)(s->object_count ? s->object_count : 1), 1) : NULL;
    int n = objects_rec(s, k, recursive, out, cap, seen, 0, 0);
    free(seen);
    return n;
}

int scene_object_colls(const Scene* s, int object, int* out, int cap) {
    const SceneCollections* c = &s->colls;
    int n = 0;
    for (int l = 0; l < c->link_count; l++)
        if (c->links[l].object == object) {
            if (out && n < cap) out[n] = c->links[l].collection;
            n++;
        }
    if (n == 0) {
        if (out && cap > 0) out[0] = 0;
        n = 1;
    }
    return n;
}

void scene_colls_object_added(Scene* s, int object) {
    if (!scene_colls_ensure(s)) return;
    int k = s->colls.active >= 0 && s->colls.active < s->colls.count ? s->colls.active : 0;
    scene_coll_link(s, k, object);
}

void scene_colls_objects_removed(Scene* s, const int* remap, int old_count) {
    SceneCollections* c = &s->colls;
    int w = 0;
    for (int l = 0; l < c->link_count; l++) {
        CollLink L = c->links[l];
        L.object = L.object >= 0 && L.object < old_count ? remap[L.object] : -1;
        if (L.object < 0) continue;
        c->links[w++] = L;
    }
    c->link_count = w;
    c->revision++;
}

void scene_colls_objects_duplicated(Scene* s, const int* copy_of, int count) {
    SceneCollections* c = &s->colls;
    int n = c->link_count;
    for (int l = 0; l < n; l++) {
        CollLink L = c->links[l];
        if (L.object < 0 || L.object >= count || copy_of[L.object] < 0) continue;
        // copies are made by struct copy (no link yet): they join their original's collections
        scene_coll_link(s, L.collection, copy_of[L.object]);
    }
    c->revision++;
}

// --- Visibility ----------------------------------------------------------------------------------------------------------

static uint8_t flags_rec(const SceneCollections* c, int k, uint8_t* memo, int depth) {
    if (k < 0 || k >= c->count) return 0;
    if (memo[k] & 0x80) return memo[k] & 0x7f;
    const Collection* col = &c->items[k];
    uint8_t f = 0;
    if (k > 0) {
        if (col->exclude) f |= COLLF_EXCLUDED;
        if (col->hide || col->hide_viewport) f |= COLLF_HIDDEN;
        if (col->hide_render) f |= COLLF_NO_RENDER;
        if (col->hide_select) f |= COLLF_NO_SELECT;
        if (depth < TL_COLL_MAX_DEPTH * 4) f |= flags_rec(c, col->parent, memo, depth + 1);
    }
    memo[k] = (uint8_t)(0x80 | f);
    return f;
}

uint8_t scene_coll_flags(const Scene* s, int k) {
    const SceneCollections* c = &s->colls;
    if (k < 0 || k >= c->count) return 0;
    uint8_t* memo = calloc((size_t)c->count, 1);
    if (!memo) return 0;
    uint8_t f = flags_rec(c, k, memo, 0);
    free(memo);
    return f;
}

// Hair instancing a collection: its objects with a mesh (recursive, in order, at most HAIR_MAX_INSTANCE_OBJECTS) become
// the hair's instanced objects.
static void hair_sync_collections(Scene* s) {
    for (int i = 0; i < s->hair_cap; i++) {
        Hair* h = &s->hairs[i];
        if (!h->used || !h->inst_collection[0]) continue;
        int k = scene_coll_find(s, h->inst_collection);
        int objs[256], n = k >= 0 ? scene_coll_objects(s, k, true, objs, 256) : 0;
        if (n > 256) n = 256;
        char names[HAIR_MAX_INSTANCE_OBJECTS][TL_HAIR_NAME_LEN];
        int m = 0;
        for (int j = 0; j < n && m < HAIR_MAX_INSTANCE_OBJECTS; j++) {
            const Object* o = &s->objects[objs[j]];
            if (!object_has_mesh(o) || o->type == OBJ_HAIR) continue;
            snprintf(names[m++], TL_HAIR_NAME_LEN, "%s", o->name);
        }
        bool same = m == h->inst_count;
        for (int j = 0; same && j < m; j++) same = strcmp(names[j], h->inst_objects[j]) == 0;
        if (same) continue;
        memcpy(h->inst_objects, names, sizeof names[0] * (size_t)m);
        h->inst_count = m;
        hair_changed(h);
    }
}

void scene_colls_update(Scene* s) {
    hair_sync_collections(s);
    SceneCollections* c = &s->colls;
    int n = s->object_count;
    if (n == 0) return;
    if (c->count <= 1) { // nothing but the Scene Collection: only the objects' own eyes
        for (int i = 0; i < n; i++) {
            Object* o = &s->objects[i];
            o->visible = !o->hide;
            o->coll_hide_render = o->coll_hide_select = false;
        }
        return;
    }
    uint8_t* memo = calloc((size_t)c->count, 1);
    uint8_t* st = calloc((size_t)n, 1); // 1 linked, 2 shown, 4 renders, 8 selectable
    if (!memo || !st) {
        free(memo);
        free(st);
        return;
    }
    for (int l = 0; l < c->link_count; l++) {
        const CollLink* L = &c->links[l];
        if (L->object < 0 || L->object >= n) continue;
        uint8_t f = flags_rec(c, L->collection, memo, 0);
        st[L->object] |= 1;
        if (f & COLLF_EXCLUDED) continue;
        if (!(f & COLLF_HIDDEN)) st[L->object] |= 2;
        if (!(f & COLLF_NO_RENDER)) st[L->object] |= 4;
        if (!(f & COLLF_NO_SELECT)) st[L->object] |= 8;
    }
    for (int i = 0; i < n; i++) {
        Object* o = &s->objects[i];
        uint8_t v = st[i] & 1 ? st[i] : 0xff; // in no collection: the Scene Collection shows it
        o->visible = !o->hide && (v & 2);
        o->coll_hide_render = !(v & 4);
        o->coll_hide_select = !(v & 8);
    }
    free(memo);
    free(st);
}

void object_set_hidden(Scene* s, int object, bool hidden) {
    if (object < 0 || object >= s->object_count) return;
    s->objects[object].hide = hidden;
    if (hidden) s->objects[object].selected = false;
    scene_colls_update(s);
}

bool object_in_view_layer(const Scene* s, int object) {
    const SceneCollections* c = &s->colls;
    bool any = false;
    for (int l = 0; l < c->link_count; l++) {
        if (c->links[l].object != object) continue;
        any = true;
        if (!(scene_coll_flags(s, c->links[l].collection) & COLLF_EXCLUDED)) return true;
    }
    return !any;
}

// --- Instancing ----------------------------------------------------------------------------------------------------------

int scene_coll_instance_into(const Scene* s, int k, mat4 world, bool render, CollInstance** out, int* n, int* cap, int owner,
                             int depth) {
    if (k < 0 || k >= s->colls.count || depth >= TL_COLL_INSTANCE_DEPTH) return 0;
    int count = scene_coll_objects(s, k, true, NULL, 0);
    if (!count) return 0;
    int* objs = malloc(sizeof *objs * (size_t)count);
    if (!objs) return 0;
    scene_coll_objects(s, k, true, objs, count);
    vec3 off = s->colls.items[k].instance_offset;
    mat4 base = mat4_mul(world, mat4_translate(v3_scale(off, -1.0f)));
    int added = 0;
    for (int i = 0; i < count; i++) {
        const Object* o = &s->objects[objs[i]];
        if (render && o->hide_render) continue;
        mat4 m = mat4_mul(base, object_matrix(o));
        if (o->type == OBJ_EMPTY && o->instance_type == OBJ_INSTANCE_COLLECTION && o->instance_collection >= 0) {
            added += scene_coll_instance_into(s, o->instance_collection, m, render, out, n, cap, owner, depth + 1);
            continue;
        }
        if (!object_has_mesh(o)) continue;
        if (*n == *cap) {
            int nc = *cap ? *cap * 2 : 64;
            CollInstance* no = realloc(*out, sizeof *no * (size_t)nc);
            if (!no) break;
            *out = no;
            *cap = nc;
        }
        (*out)[*n].m = m;
        (*out)[*n].object = objs[i];
        (*out)[*n].owner = owner;
        (*n)++;
        added++;
    }
    free(objs);
    return added;
}

CollInstance* scene_coll_instances(const Scene* s, bool render, int* n) {
    *n = 0;
    CollInstance* out = NULL;
    int cap = 0;
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if (o->type != OBJ_EMPTY || o->instance_type != OBJ_INSTANCE_COLLECTION || o->instance_collection < 0) continue;
        if (render ? !object_renders(o) : !o->visible) continue;
        scene_coll_instance_into(s, o->instance_collection, object_matrix(o), render, &out, n, &cap, i, 0);
    }
    return out;
}

bool scene_coll_bounds(const Scene* s, int k, vec3* lo, vec3* hi) {
    CollInstance* inst = NULL;
    int n = 0, cap = 0;
    scene_coll_instance_into(s, k, mat4_identity(), false, &inst, &n, &cap, -1, 0);
    bool any = false;
    *lo = v3(1e30f, 1e30f, 1e30f);
    *hi = v3(-1e30f, -1e30f, -1e30f);
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[inst[i].object];
        const Mesh* m = object_eval_mesh(s, o);
        if (!m || !m->vert_count) continue;
        for (int c = 0; c < 8; c++) {
            vec3 p = v3(c & 1 ? m->bmax.x : m->bmin.x, c & 2 ? m->bmax.y : m->bmin.y, c & 4 ? m->bmax.z : m->bmin.z);
            p = mat4_mul_point(inst[i].m, p);
            *lo = v3_min(*lo, p);
            *hi = v3_max(*hi, p);
            any = true;
        }
    }
    free(inst);
    return any;
}

void coll_color_rgb(int tag, float rgb[3]) {
    // Blender's default theme: collection_color[0..7] (red, orange, yellow, green, blue, violet, pink, brown)
    static const unsigned char cols[COLL_COLOR_COUNT][3] = { { 0xe2, 0x60, 0x60 }, { 0xf1, 0xa3, 0x55 }, { 0xe4, 0xdd, 0x52 },
                                                             { 0x9b, 0xc5, 0x6b }, { 0x46, 0x9a, 0xe6 }, { 0x8d, 0x59, 0xda },
                                                             { 0xd6, 0x5b, 0xa9 }, { 0x92, 0x6c, 0x4e } };
    if (tag < 0 || tag >= COLL_COLOR_COUNT) {
        rgb[0] = rgb[1] = rgb[2] = 0.85f;
        return;
    }
    for (int k = 0; k < 3; k++) rgb[k] = cols[tag][k] / 255.0f;
}

void scene_colls_merge(Scene* dst, const Scene* src, int base) {
    const SceneCollections* sc = &src->colls;
    int nobj = src->object_count;
    if (!scene_colls_ensure(dst)) return;
    int into = dst->colls.active >= 0 && dst->colls.active < dst->colls.count ? dst->colls.active : 0;
    int* map = malloc(sizeof *map * (size_t)(sc->count > 0 ? sc->count : 1));
    if (!map) return;
    map[0] = into;
    for (int i = 1; i < sc->count; i++) {
        map[i] = scene_coll_new(dst, into, sc->items[i].name);
        if (map[i] < 0) map[i] = into;
    }
    for (int i = 1; i < sc->count; i++) {
        if (map[i] == into) continue;
        Collection* c = &dst->colls.items[map[i]];
        char name[TL_COLL_NAME_LEN];
        memcpy(name, c->name, sizeof name);
        int p = sc->items[i].parent;
        *c = sc->items[i];
        memcpy(c->name, name, sizeof name);
        c->parent = p >= 0 && p < sc->count ? map[p] : into;
    }
    // the objects in the imported collections leave the active one (scene_new_object put them there)
    for (int l = 0; l < sc->link_count; l++) {
        const CollLink* L = &sc->links[l];
        if (L->object < 0 || L->object >= nobj || L->collection <= 0 || L->collection >= sc->count) continue;
        int o = base + L->object;
        if (o >= dst->object_count) continue;
        bool in_master = false;
        for (int k = 0; k < sc->link_count && !in_master; k++)
            in_master = sc->links[k].object == L->object && sc->links[k].collection == 0;
        if (!in_master) scene_coll_unlink(dst, into, o);
        scene_coll_link(dst, map[L->collection], o);
    }
    for (int j = 0; j < nobj && base + j < dst->object_count; j++) { // instancing empties: the merged collections
        Object* o = &dst->objects[base + j];
        int c = o->instance_collection;
        o->instance_collection = c >= 0 && c < sc->count && sc->count > 1 ? map[c] : -1;
        if (o->instance_collection < 0) o->instance_type = OBJ_INSTANCE_NONE;
        int* refs[2] = { &o->lx.receivers, &o->lx.blockers }; // light and shadow linking
        for (int k = 0; k < 2; k++) *refs[k] = *refs[k] > 0 && *refs[k] - 1 < sc->count ? map[*refs[k] - 1] + 1 : 0;
    }
    free(map);
    scene_colls_update(dst);
}

// --- Outliner operations ---------------------------------------------------------------------------------------------

bool* coll_restrict_flag(Collection* c, int r) {
    switch (r) {
    case COLLR_EXCLUDE: return &c->exclude;
    case COLLR_SELECT: return &c->hide_select;
    case COLLR_HIDE: return &c->hide;
    case COLLR_VIEWPORT: return &c->hide_viewport;
    case COLLR_RENDER: return &c->hide_render;
    default: return NULL;
    }
}

void scene_coll_restrict_recursive(Scene* s, int c, int r, bool value) {
    SceneCollections* cs = &s->colls;
    if (c <= 0 || c >= cs->count) return;
    for (int k = 1; k < cs->count; k++) {
        bool* f = scene_coll_is_ancestor(s, c, k) ? coll_restrict_flag(&cs->items[k], r) : NULL;
        if (f) *f = value;
    }
    cs->revision++;
    scene_colls_update(s);
}

int scene_coll_restrict_isolate(Scene* s, int c, int r) {
    SceneCollections* cs = &s->colls;
    if (c <= 0 || c >= cs->count || !coll_restrict_flag(&cs->items[c], r)) return 0;
    // already isolated (it and its family free, everything else restricted): a second Ctrl+click frees everything
    bool isolated = true;
    for (int k = 1; k < cs->count && isolated; k++) {
        bool family = scene_coll_is_ancestor(s, c, k) || scene_coll_is_ancestor(s, k, c);
        isolated = *coll_restrict_flag(&cs->items[k], r) == !family;
    }
    int changed = 0;
    for (int k = 1; k < cs->count; k++) {
        bool family = scene_coll_is_ancestor(s, c, k) || scene_coll_is_ancestor(s, k, c);
        bool want = isolated ? false : !family;
        bool* f = coll_restrict_flag(&cs->items[k], r);
        if (*f != want) *f = want, changed++;
    }
    cs->revision++;
    scene_colls_update(s);
    return changed;
}

int scene_object_isolate(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return 0;
    bool isolated = !s->objects[object].hide;
    for (int i = 0; i < s->object_count && isolated; i++)
        if (i != object && object_in_view_layer(s, i)) isolated = s->objects[i].hide;
    int changed = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (i != object && !object_in_view_layer(s, i)) continue;
        bool want = isolated ? false : i != object;
        if (s->objects[i].hide != want) s->objects[i].hide = want, changed++;
    }
    scene_colls_update(s);
    return changed;
}

static int dup_rec(Scene* s, int src, int parent, int depth) {
    if (depth > TL_COLL_MAX_DEPTH) return -1;
    int kids = scene_coll_children(s, src, NULL, 0);
    int* list = kids ? malloc(sizeof *list * (size_t)kids) : NULL;
    if (kids && !list) return -1;
    if (kids) scene_coll_children(s, src, list, kids);
    char base[TL_COLL_NAME_LEN];
    memcpy(base, s->colls.items[src].name, sizeof base);
    int n = scene_coll_new(s, parent, base); // appended: the indices already known stay valid
    if (n < 0) {
        free(list);
        return -1;
    }
    Collection* d = &s->colls.items[n];
    const Collection* o = &s->colls.items[src];
    d->color = o->color;
    d->exclude = o->exclude;
    d->hide = o->hide;
    d->hide_viewport = o->hide_viewport;
    d->hide_render = o->hide_render;
    d->hide_select = o->hide_select;
    d->expanded = o->expanded;
    d->instance_offset = o->instance_offset;
    for (int i = 0, lc = s->colls.link_count; i < lc; i++)
        if (s->colls.links[i].collection == src) scene_coll_link(s, n, s->colls.links[i].object);
    for (int k = 0; k < kids; k++) dup_rec(s, list[k], n, depth + 1);
    free(list);
    return n;
}

int scene_coll_duplicate_linked(Scene* s, int c) {
    SceneCollections* cs = &s->colls;
    if (c <= 0 || c >= cs->count) return -1;
    int parent = cs->items[c].parent;
    int top = dup_rec(s, c, parent, 0);
    if (top < 0) return -1;
    char name[TL_COLL_NAME_LEN];
    memcpy(name, cs->items[top].name, sizeof name);
    // right after the original among its siblings (the next sibling, else last)
    int before = -1;
    for (int k = c + 1; k < cs->count && before < 0; k++)
        if (k != top && cs->items[k].parent == parent) before = k;
    scene_coll_move(s, top, parent, before);
    cs->revision++;
    scene_colls_update(s);
    return scene_coll_find(s, name);
}

void scene_coll_expand(Scene* s, int c, bool open, bool recursive) {
    SceneCollections* cs = &s->colls;
    if (c < 0 || c >= cs->count) return;
    for (int k = 0; k < cs->count; k++)
        if (k == c || (recursive && scene_coll_is_ancestor(s, c, k))) cs->items[k].expanded = open;
}

void scene_coll_select_all(Scene* s, bool select) {
    for (int k = 0; k < s->colls.count; k++) s->colls.items[k].selected = select && k > 0;
}

int scene_coll_selected_count(const Scene* s) {
    int n = 0;
    for (int k = 1; k < s->colls.count; k++) n += s->colls.items[k].selected;
    return n;
}

static int lower_ascii(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

bool coll_name_matches(const char* name, const char* filter) {
    if (!filter || !filter[0]) return true;
    if (!name) return false;
    // each space-separated word must appear somewhere in the name
    const char* w = filter;
    while (*w) {
        while (*w == ' ') w++;
        if (!*w) break;
        const char* e = w;
        while (*e && *e != ' ') e++;
        size_t wl = (size_t)(e - w);
        bool found = false;
        for (const char* p = name; *p && !found; p++) {
            size_t i = 0;
            while (i < wl && p[i] && lower_ascii((unsigned char)p[i]) == lower_ascii((unsigned char)w[i])) i++;
            found = i == wl;
        }
        if (!found) return false;
        w = e;
    }
    return true;
}

int scene_outliner_box_select(Scene* s, const OutlinerBoxRow* rows, int n, float y0, float y1, int op, bool objects_ok) {
    if (y0 > y1) {
        float t = y0;
        y0 = y1;
        y1 = t;
    }
    if (op == COLL_BOX_SET) {
        scene_coll_select_all(s, false);
        if (objects_ok)
            for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
    }
    bool sel = op != COLL_BOX_SUB;
    int hits = 0, first = -1;
    for (int k = 0; k < n; k++) {
        const OutlinerBoxRow* r = &rows[k];
        if (r->y1 < y0 || r->y0 > y1) continue;
        hits++;
        if (r->collection > 0 && r->collection < s->colls.count) {
            s->colls.items[r->collection].selected = sel;
        } else if (objects_ok && r->object >= 0 && r->object < s->object_count) {
            Object* o = &s->objects[r->object];
            if (sel && (!o->visible || o->coll_hide_select)) continue;
            o->selected = sel;
            if (sel && first < 0) first = r->object;
        }
    }
    if (objects_ok) {
        bool active_sel = s->active >= 0 && s->active < s->object_count && s->objects[s->active].selected;
        if (!active_sel && first >= 0) s->active = first;
    }
    return hits;
}

bool scene_outliner_range_select(Scene* s, const int* rows, int n, int anchor, int object, bool extend) {
    int a = -1, b = -1;
    for (int k = 0; k < n; k++) {
        if (rows[k] == anchor && a < 0) a = k;
        if (rows[k] == object && b < 0) b = k;
    }
    if (a < 0 || b < 0) return false;
    if (a > b) {
        int t = a;
        a = b;
        b = t;
    }
    if (!extend)
        for (int i = 0; i < s->object_count; i++) s->objects[i].selected = false;
    for (int k = a; k <= b; k++) {
        int i = rows[k];
        if (i >= 0 && i < s->object_count) s->objects[i].selected = true;
    }
    s->active = object;
    return true;
}

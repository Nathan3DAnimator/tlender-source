#include "mesh_attr.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "platform.h"

static volatile int32_t g_attr_serial; // shared by every mesh (two meshes' revisions compare); writers may be threads

static uint64_t next_revision(void) { return (uint64_t)(uint32_t)tl_atomic_add(&g_attr_serial, 1); }

uint32_t mesh_attr_domain_count(const Mesh* m, int domain) {
    if (domain == MESH_ATTR_CORNER) return m->loop_count;
    if (domain == MESH_ATTR_FACE) return m->face_count;
    if (domain == MESH_ATTR_EDGE) return m->edge_count + m->loose_count;
    return m->vert_count;
}

static bool attr_valid(const Mesh* m, const MeshAttr* a) {
    return a->data && a->count == mesh_attr_domain_count(m, a->domain);
}

static MeshAttr* attr_lookup(const Mesh* m, const char* name) {
    if (!m || !m->attrs || !name || !name[0]) return NULL;
    for (int i = 0; i < m->attrs->count; i++)
        if (strcmp(m->attrs->items[i].name, name) == 0) return &m->attrs->items[i];
    return NULL;
}

const MeshAttr* mesh_attr_find(const Mesh* m, const char* name) {
    MeshAttr* a = attr_lookup(m, name);
    return a && attr_valid(m, a) ? a : NULL;
}

const MeshAttr* mesh_attr_first_color(const Mesh* m) {
    if (!m || !m->attrs) return NULL;
    for (int i = 0; i < m->attrs->count; i++) // a .blend's default (render) color attribute, else the first
        if (m->attrs->items[i].is_color && (m->attrs->items[i].flags & MATTR_DEFAULT_COLOR) && attr_valid(m, &m->attrs->items[i]))
            return &m->attrs->items[i];
    for (int i = 0; i < m->attrs->count; i++)
        if (m->attrs->items[i].is_color && attr_valid(m, &m->attrs->items[i])) return &m->attrs->items[i];
    return NULL;
}

// Room for `count` elements (kept values, new ones zero)
static bool attr_reserve(MeshAttr* a, uint32_t count) {
    if (count <= a->cap && a->data) return true;
    uint32_t nc = a->cap ? a->cap : 16;
    while (nc < count) nc *= 2;
    float* p = realloc(a->data, sizeof(float) * (size_t)nc * a->comps);
    if (!p) return false;
    memset(p + (size_t)a->cap * a->comps, 0, sizeof(float) * (size_t)(nc - a->cap) * a->comps);
    a->data = p;
    a->cap = nc;
    return true;
}

MeshAttr* mesh_attr_get(Mesh* m, const char* name) { return attr_lookup(m, name); }

float* mesh_attr_ensure(Mesh* m, const char* name, int domain, int comps, bool is_color) {
    return mesh_attr_ensure_n(m, name, domain, comps, is_color, mesh_attr_domain_count(m, domain));
}

float* mesh_attr_ensure_n(Mesh* m, const char* name, int domain, int comps, bool is_color, uint32_t count) {
    if (!name || !name[0] || strlen(name) >= MESH_ATTR_NAME_LEN || (comps < 1 || comps > 4)) return NULL;
    if (domain < MESH_ATTR_POINT || domain > MESH_ATTR_EDGE) return NULL;
    if (!m->attrs) {
        m->attrs = calloc(1, sizeof *m->attrs);
        if (!m->attrs) return NULL;
    }
    MeshAttrs* as = m->attrs;
    MeshAttr* a = attr_lookup(m, name);
    if (!a) {
        if (as->count == as->cap) {
            int nc = as->cap ? as->cap * 2 : 4;
            MeshAttr* p = realloc(as->items, sizeof *p * (size_t)nc);
            if (!p) return NULL;
            as->items = p;
            as->cap = nc;
        }
        a = &as->items[as->count++];
        memset(a, 0, sizeof *a);
        snprintf(a->name, sizeof a->name, "%s", name);
    }
    a->is_color = is_color;
    if (!a->data || a->count != count || a->domain != domain || a->comps != comps) {
        free(a->data);
        a->data = NULL;
        a->cap = 0;
        a->domain = (uint8_t)domain;
        a->comps = (uint8_t)comps;
        a->count = 0;
        if (!attr_reserve(a, count ? count : 1)) return NULL;
        memset(a->data, 0, sizeof(float) * (size_t)a->cap * comps);
        a->count = count;
        a->revision = next_revision();
    }
    return a->data;
}

void mesh_attr_changed(Mesh* m, const char* name) {
    MeshAttr* a = attr_lookup(m, name);
    if (a) a->revision = next_revision();
    // Blender's custom normals: the render vertices take them now (and on every later positions update)
    if (a && strcmp(name, MESH_ATTR_CUSTOM_NORMAL) == 0 && m->rverts && m->rvert_count == m->loop_count) {
        mesh_custom_normals_apply(m, NULL);
        m->gpu_dirty = true;
    }
}

bool mesh_attr_remove(Mesh* m, const char* name) {
    MeshAttr* a = attr_lookup(m, name);
    if (!a) return false;
    free(a->data);
    int i = (int)(a - m->attrs->items);
    memmove(a, a + 1, sizeof *a * (size_t)(m->attrs->count - i - 1));
    m->attrs->count--;
    return true;
}

bool mesh_attr_set_active_color(Mesh* m, const char* name) {
    MeshAttr* a = attr_lookup(m, name);
    if (!a || !a->is_color) return false;
    for (int k = 0; k < m->attrs->count; k++) // the user's pick replaces a .blend's default / active ones
        m->attrs->items[k].flags &= (uint8_t)~(MATTR_DEFAULT_COLOR | MATTR_ACTIVE_COLOR);
    a->flags |= MATTR_DEFAULT_COLOR | MATTR_ACTIVE_COLOR;
    int i = (int)(a - m->attrs->items);
    if (i == 0) return true;
    MeshAttr keep = *a;
    memmove(m->attrs->items + 1, m->attrs->items, sizeof keep * (size_t)i);
    m->attrs->items[0] = keep;
    m->attrs->items[0].revision = next_revision(); // what reads the first color reads another one
    return true;
}

bool mesh_attr_rename(Mesh* m, const char* name, const char* new_name) {
    MeshAttr* a = attr_lookup(m, name);
    if (!a || !new_name || !new_name[0] || strlen(new_name) >= MESH_ATTR_NAME_LEN) return false;
    if (strcmp(name, new_name) == 0) return true;
    if (attr_lookup(m, new_name)) return false;
    snprintf(a->name, sizeof a->name, "%s", new_name);
    a->revision = next_revision();
    return true;
}

void mesh_attrs_free(MeshAttrs* a) {
    if (!a) return;
    for (int i = 0; i < a->count; i++) free(a->items[i].data);
    free(a->items);
    free(a);
}

static bool attr_copy_into(MeshAttr* d, const MeshAttr* s) {
    *d = *s;
    d->data = NULL;
    d->cap = 0;
    if (!s->data) return true;
    size_t n = (size_t)(s->count ? s->count : 1) * s->comps;
    d->data = malloc(sizeof(float) * n);
    if (!d->data) return false;
    memcpy(d->data, s->data, sizeof(float) * (size_t)s->count * s->comps);
    d->cap = s->count ? s->count : 1;
    return true;
}

MeshAttrs* mesh_attrs_copy(const MeshAttrs* a) {
    if (!a || a->count == 0) return NULL;
    MeshAttrs* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    c->items = calloc((size_t)a->count, sizeof *c->items);
    if (!c->items) {
        free(c);
        return NULL;
    }
    c->cap = a->count;
    for (int i = 0; i < a->count; i++)
        if (attr_copy_into(&c->items[c->count], &a->items[i])) c->count++;
    return c;
}

bool mesh_attrs_equal(const MeshAttrs* a, const MeshAttrs* b) {
    int na = a ? a->count : 0, nb = b ? b->count : 0;
    if (na != nb) return false;
    for (int i = 0; i < na; i++) {
        const MeshAttr *x = &a->items[i], *y = &b->items[i];
        if (strcmp(x->name, y->name) != 0 || x->domain != y->domain || x->comps != y->comps || x->count != y->count ||
            x->is_color != y->is_color || x->revision != y->revision || (x->data == NULL) != (y->data == NULL))
            return false;
        if (x->data && memcmp(x->data, y->data, sizeof(float) * (size_t)x->count * x->comps) != 0) return false;
    }
    return true;
}

void mesh_attr_corner_value(const Mesh* m, const MeshAttr* a, uint32_t face, uint32_t loop, float out[4]) {
    uint32_t e = a->domain == MESH_ATTR_CORNER ? loop : a->domain == MESH_ATTR_FACE ? face : m->loops[loop];
    out[3] = 1.0f;
    if (e >= a->count || a->domain == MESH_ATTR_EDGE) { // edges: nothing at a corner
        out[0] = out[1] = out[2] = 0.0f;
        return;
    }
    const float* v = a->data + (size_t)e * a->comps;
    if (a->comps == 1) {
        out[0] = out[1] = out[2] = v[0];
        return;
    }
    if (a->comps == 2) { // another UV map (M6c): (u, v, 0)
        out[0] = v[0], out[1] = v[1], out[2] = 0.0f;
        return;
    }
    out[0] = v[0], out[1] = v[1], out[2] = v[2];
    if (a->comps == 4) out[3] = v[3];
}

static bool same_counts(const Mesh* a, const Mesh* b) {
    return a->vert_count == b->vert_count && a->loop_count == b->loop_count && a->face_count == b->face_count;
}

const MeshAttr* mesh_attr_pick(const Mesh* eval, const Mesh* base, const char* name, const Mesh** owner) {
    const MeshAttr* ae = eval ? mesh_attr_find(eval, name) : NULL;
    const MeshAttr* ab = NULL;
    if (base && base != eval && (!eval || same_counts(base, eval))) ab = mesh_attr_find(base, name);
    const MeshAttr* r = ae;
    const Mesh* o = eval;
    if (ab && (!ae || ab->revision > ae->revision)) r = ab, o = base;
    if (owner) *owner = r ? o : NULL;
    return r;
}

void mesh_attrs_sync(Mesh* dst, const Mesh* src) {
    if (!src->attrs || !same_counts(dst, src)) return;
    for (int i = 0; i < src->attrs->count; i++) {
        const MeshAttr* s = &src->attrs->items[i];
        if (!attr_valid(src, s)) continue;
        MeshAttr* d = attr_lookup(dst, s->name);
        if (d && attr_valid(dst, d) && d->domain == s->domain && d->comps == s->comps && d->revision >= s->revision) continue;
        float* p = mesh_attr_ensure(dst, s->name, s->domain, s->comps, s->is_color);
        if (!p) continue;
        memcpy(p, s->data, sizeof(float) * (size_t)s->count * s->comps);
        MeshAttr* nd = attr_lookup(dst, s->name);
        if (nd) nd->revision = s->revision;
    }
}

// --- Hooks of the topology functions ---

void mesh_attrs_vert_added(Mesh* m) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++) {
        MeshAttr* a = &m->attrs->items[i];
        if (a->domain != MESH_ATTR_POINT || a->count + 1 != m->vert_count || !attr_reserve(a, m->vert_count)) continue;
        memset(a->data + (size_t)a->count * a->comps, 0, sizeof(float) * a->comps);
        a->count++;
    }
}

void mesh_attrs_vert_copy(Mesh* m, uint32_t dst, uint32_t src) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++) {
        MeshAttr* a = &m->attrs->items[i];
        if (a->domain != MESH_ATTR_POINT || !attr_valid(m, a) || dst >= a->count || src >= a->count) continue;
        memcpy(a->data + (size_t)dst * a->comps, a->data + (size_t)src * a->comps, sizeof(float) * a->comps);
    }
}

void mesh_attrs_vert_interp(Mesh* m, uint32_t dst, const uint32_t* src, const float* w, int n) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++) {
        MeshAttr* a = &m->attrs->items[i];
        if (a->domain != MESH_ATTR_POINT || !attr_valid(m, a) || dst >= a->count) continue;
        for (int c = 0; c < a->comps; c++) {
            float x = 0.0f;
            for (int k = 0; k < n; k++)
                if (src[k] < a->count) x += a->data[(size_t)src[k] * a->comps + c] * w[k];
            a->data[(size_t)dst * a->comps + c] = x;
        }
    }
}

void mesh_attrs_face_added(Mesh* m, uint32_t corners) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++) {
        MeshAttr* a = &m->attrs->items[i];
        uint32_t add = a->domain == MESH_ATTR_FACE ? 1 : a->domain == MESH_ATTR_CORNER ? corners : 0;
        uint32_t want = mesh_attr_domain_count(m, a->domain);
        if (!add || a->count + add != want || !attr_reserve(a, want)) continue;
        memset(a->data + (size_t)a->count * a->comps, 0, sizeof(float) * add * a->comps);
        a->count = want;
    }
}

static void attr_compact(MeshAttr* a, const uint32_t* remap, uint32_t old_count, uint32_t new_count) {
    for (uint32_t i = 0; i < old_count; i++)
        if (remap[i] != UINT32_MAX && remap[i] != i)
            memmove(a->data + (size_t)remap[i] * a->comps, a->data + (size_t)i * a->comps, sizeof(float) * a->comps);
    a->count = new_count;
}

void mesh_attrs_remap_verts(Mesh* m, const uint32_t* remap, uint32_t old_count, uint32_t new_count) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++) {
        MeshAttr* a = &m->attrs->items[i];
        if (a->domain == MESH_ATTR_POINT && a->data && a->count == old_count) attr_compact(a, remap, old_count, new_count);
    }
}

void mesh_attrs_remap_faces(Mesh* m, const uint32_t* fremap, uint32_t old_faces, const uint32_t* lremap, uint32_t old_loops) {
    for (int i = 0; m->attrs && i < m->attrs->count; i++) {
        MeshAttr* a = &m->attrs->items[i];
        if (!a->data) continue;
        if (a->domain == MESH_ATTR_FACE && a->count == old_faces) attr_compact(a, fremap, old_faces, m->face_count);
        else if (a->domain == MESH_ATTR_CORNER && a->count == old_loops) attr_compact(a, lremap, old_loops, m->loop_count);
    }
}

// --- .tlend ---

void mesh_attrs_write(FILE* f, const Mesh* m) {
    int n = 0;
    for (int i = 0; m->attrs && i < m->attrs->count; i++) n += attr_valid(m, &m->attrs->items[i]) ? 1 : 0;
    if (!n) return;
    fprintf(f, "mattr %d\n", n);
    for (int i = 0; i < m->attrs->count; i++) {
        const MeshAttr* a = &m->attrs->items[i];
        if (!attr_valid(m, a)) continue;
        // the domain's field also holds the .blend's type and flags (older files: 0)
        fprintf(f, "ma %d %d %d %u %s\n", a->domain | a->btype << 8 | a->flags << 16, a->comps, a->is_color ? 1 : 0,
                a->count, a->name);
        fputs("md", f);
        size_t nv = (size_t)a->count * a->comps;
        for (size_t k = 0; k < nv; k++) fprintf(f, " %.9g", a->data[k]);
        fputc('\n', f);
    }
}

bool mesh_attrs_read(Mesh* m, int n, MeshAttrReadLine read_line, void* user) {
    for (int i = 0; i < n; i++) {
        char* line = NULL;
        int domain, comps, color, nch = 0;
        unsigned count;
        if (!read_line(user, &line) || sscanf(line, "ma %d %d %d %u %n", &domain, &comps, &color, &count, &nch) != 4 || nch <= 0)
            return false;
        char name[MESH_ATTR_NAME_LEN];
        snprintf(name, sizeof name, "%s", line + nch);
        if (!read_line(user, &line) || strncmp(line, "md", 2) != 0) return false;
        int btype = (domain >> 8) & 0xff, flags = (domain >> 16) & 0xff;
        domain &= 0xff;
        // edge attributes: the edges may not be rebuilt yet
        float* d = count == mesh_attr_domain_count(m, domain) || domain == MESH_ATTR_EDGE
                       ? mesh_attr_ensure_n(m, name, domain, comps, color != 0, count) : NULL;
        if (d) {
            MeshAttr* a = attr_lookup(m, name);
            a->btype = (uint8_t)btype;
            a->flags = (uint8_t)flags;
        }
        const char* p = line + 2;
        size_t nv = (size_t)count * (comps > 0 ? (size_t)comps : 0);
        for (size_t k = 0; d && k < nv; k++) {
            char* end;
            float v = strtof(p, &end);
            if (end == p) break;
            d[k] = v;
            p = end;
        }
        if (d) mesh_attr_changed(m, name);
    }
    return true;
}

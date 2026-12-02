// The geometry container of the geometry nodes (geometry.h): components, attributes by domain, moving values between
// domains and types, transfer between geometries, the mesh that leaves the tree and the text form.
#include "geometry.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "mesh.h"
#include "mesh_attr.h"
#include "mod_mesh.h"

// ======================================================================================================================
// Names and sizes
// ======================================================================================================================

const char* geometry_domain_name(int domain) {
    static const char* const n[GEO_DOMAIN_COUNT] = { N_("Ponto"), N_("Aresta"), N_("Face"), N_("Canto da face"), N_("Spline"), N_("Instância") };
    return domain >= 0 && domain < GEO_DOMAIN_COUNT ? n[domain] : "";
}
const char* geometry_component_name(int comp) {
    static const char* const n[GEO_COMP_COUNT] = { N_("Malha"), N_("Curvas"), N_("Nuvem de pontos"), N_("Instâncias"), N_("Volume") };
    return comp >= 0 && comp < GEO_COMP_COUNT ? n[comp] : "";
}
const char* geometry_attr_type_name(int type) {
    static const char* const n[GEO_ATTR_TYPE_COUNT] = { N_("Float"), N_("Inteiro"), N_("Booleano"), N_("Vetor"), N_("Cor") };
    return type >= 0 && type < GEO_ATTR_TYPE_COUNT ? n[type] : "";
}
int geometry_attr_type_size(int type) {
    static const int s[GEO_ATTR_TYPE_COUNT] = { 4, 4, 1, 12, 16 };
    return type >= 0 && type < GEO_ATTR_TYPE_COUNT ? s[type] : 0;
}
int geometry_attr_type_comps(int type) {
    static const int c[GEO_ATTR_TYPE_COUNT] = { 1, 1, 1, 3, 4 };
    return type >= 0 && type < GEO_ATTR_TYPE_COUNT ? c[type] : 0;
}

bool geometry_comp_has_domain(int comp, int domain) {
    switch (comp) {
    case GEO_COMP_MESH: return domain == GEO_DOMAIN_POINT || domain == GEO_DOMAIN_EDGE || domain == GEO_DOMAIN_FACE || domain == GEO_DOMAIN_CORNER;
    case GEO_COMP_CURVES: return domain == GEO_DOMAIN_POINT || domain == GEO_DOMAIN_CURVE;
    case GEO_COMP_POINTS: return domain == GEO_DOMAIN_POINT;
    case GEO_COMP_INSTANCES: return domain == GEO_DOMAIN_INSTANCE;
    default: return false;
    }
}

bool geometry_has(const Geometry* g, int comp) {
    if (!g) return false;
    switch (comp) {
    case GEO_COMP_MESH: return g->mesh != NULL;
    case GEO_COMP_CURVES: return g->curves != NULL;
    case GEO_COMP_POINTS: return g->points != NULL;
    case GEO_COMP_INSTANCES: return g->inst != NULL;
    case GEO_COMP_VOLUME: return g->volume != NULL;
    default: return false;
    }
}

uint32_t geometry_domain_size(const Geometry* g, int comp, int domain) {
    if (!g || !geometry_comp_has_domain(comp, domain)) return 0;
    switch (comp) {
    case GEO_COMP_MESH: {
        const Mesh* m = g->mesh;
        if (!m) return 0;
        switch (domain) {
        case GEO_DOMAIN_POINT: return m->vert_count;
        case GEO_DOMAIN_EDGE: return m->edge_count + m->loose_count;
        case GEO_DOMAIN_FACE: return m->face_count;
        default: return m->loop_count;
        }
    }
    case GEO_COMP_CURVES: return !g->curves ? 0 : domain == GEO_DOMAIN_POINT ? g->curves->point_count : g->curves->curve_count;
    case GEO_COMP_POINTS: return g->points ? g->points->count : 0;
    case GEO_COMP_INSTANCES: return g->inst ? g->inst->count : 0;
    default: return 0;
    }
}

bool geometry_is_empty(const Geometry* g) {
    if (!g) return true;
    for (int c = 0; c < GEO_COMP_COUNT; c++)
        if (geometry_has(g, c)) {
            if (c == GEO_COMP_VOLUME ? g->volume->grid_count > 0 : c == GEO_COMP_MESH ? g->mesh->vert_count > 0 : geometry_domain_size(g, c, c == GEO_COMP_INSTANCES ? GEO_DOMAIN_INSTANCE : GEO_DOMAIN_POINT) > 0)
                return false;
        }
    return true;
}

// ======================================================================================================================
// Attribute lists
// ======================================================================================================================

static void attrs_free(GeoAttrs* a) {
    for (int i = 0; i < a->count; i++) free(a->items[i].data);
    free(a->items);
    memset(a, 0, sizeof *a);
}

static bool attrs_copy(GeoAttrs* dst, const GeoAttrs* src) {
    memset(dst, 0, sizeof *dst);
    if (!src->count) return true;
    dst->items = calloc((size_t)src->count, sizeof *dst->items);
    if (!dst->items) return false;
    dst->cap = src->count;
    for (int i = 0; i < src->count; i++) {
        const GeoAttr* s = &src->items[i];
        GeoAttr* d = &dst->items[i];
        *d = *s;
        size_t bytes = (size_t)s->count * (size_t)geometry_attr_type_size(s->type);
        d->data = malloc(bytes ? bytes : 1);
        if (!d->data) {
            dst->count = i;
            attrs_free(dst);
            return false;
        }
        if (bytes) memcpy(d->data, s->data, bytes);
        dst->count = i + 1;
    }
    return true;
}

GeoAttrs* geometry_attrs(Geometry* g, int comp) { return g && comp >= 0 && comp < GEO_COMP_COUNT ? &g->attrs[comp] : NULL; }

const GeoAttr* geometry_attr_find(const Geometry* g, int comp, const char* name) {
    if (!g || comp < 0 || comp >= GEO_COMP_COUNT || !name) return NULL;
    const GeoAttrs* a = &g->attrs[comp];
    for (int i = 0; i < a->count; i++)
        if (strcmp(a->items[i].name, name) == 0) {
            const GeoAttr* at = &a->items[i];
            return at->count == geometry_domain_size(g, comp, at->domain) ? at : NULL; // a stale one is not there
        }
    return NULL;
}

void* geometry_attr_ensure(Geometry* g, int comp, const char* name, int domain, int type) {
    if (!g || !name || !name[0] || strlen(name) >= GEO_ATTR_NAME_LEN || !geometry_comp_has_domain(comp, domain) ||
        type < 0 || type >= GEO_ATTR_TYPE_COUNT || strcmp(name, "position") == 0)
        return NULL;
    uint32_t n = geometry_domain_size(g, comp, domain);
    size_t bytes = (size_t)n * (size_t)geometry_attr_type_size(type);
    GeoAttrs* a = &g->attrs[comp];
    GeoAttr* at = NULL;
    for (int i = 0; i < a->count; i++)
        if (strcmp(a->items[i].name, name) == 0) at = &a->items[i];
    if (at && at->domain == domain && at->type == type && at->count == n) return at->data;
    if (!at) {
        if (a->count >= a->cap) {
            int cap = a->cap ? a->cap * 2 : 4;
            GeoAttr* items = realloc(a->items, sizeof *items * (size_t)cap);
            if (!items) return NULL;
            a->items = items;
            a->cap = cap;
        }
        at = &a->items[a->count++];
        memset(at, 0, sizeof *at);
        snprintf(at->name, sizeof at->name, "%s", name);
    }
    void* data = calloc(bytes ? bytes : 1, 1);
    if (!data) {
        if (!at->data) a->count--; // the new one goes away
        return NULL;
    }
    free(at->data);
    at->data = data;
    at->domain = (uint8_t)domain;
    at->type = (uint8_t)type;
    at->count = n;
    return data;
}

bool geometry_attr_remove(Geometry* g, int comp, const char* name) {
    if (!g || comp < 0 || comp >= GEO_COMP_COUNT || !name) return false;
    GeoAttrs* a = &g->attrs[comp];
    for (int i = 0; i < a->count; i++)
        if (strcmp(a->items[i].name, name) == 0) {
            free(a->items[i].data);
            memmove(&a->items[i], &a->items[i + 1], sizeof *a->items * (size_t)(a->count - i - 1));
            a->count--;
            return true;
        }
    return false;
}

// ======================================================================================================================
// The container
// ======================================================================================================================

Geometry* geometry_new(void) {
    Geometry* g = calloc(1, sizeof *g);
    if (g) g->refs = 1;
    return g;
}

static void mesh_attrs_to_geo(Geometry* g, const Mesh* m) {
    if (!m->attrs) return;
    for (int i = 0; i < m->attrs->count; i++) {
        const MeshAttr* a = &m->attrs->items[i];
        if (mesh_attr_find(m, a->name) != a || a->domain == MESH_ATTR_EDGE) continue; // stale; a .blend's edge ones
        int domain = a->domain == MESH_ATTR_POINT ? GEO_DOMAIN_POINT : a->domain == MESH_ATTR_CORNER ? GEO_DOMAIN_CORNER : GEO_DOMAIN_FACE;
        int type = a->comps == 1 ? GEO_ATTR_FLOAT : a->comps == 3 && !a->is_color ? GEO_ATTR_VEC3 : GEO_ATTR_COLOR;
        void* d = geometry_attr_ensure(g, GEO_COMP_MESH, a->name, domain, type);
        if (!d) continue;
        if (type == GEO_ATTR_COLOR && a->comps == 3) {
            float* o = d;
            for (uint32_t k = 0; k < a->count; k++) {
                o[k * 4 + 0] = a->data[k * 3 + 0];
                o[k * 4 + 1] = a->data[k * 3 + 1];
                o[k * 4 + 2] = a->data[k * 3 + 2];
                o[k * 4 + 3] = 1.0f;
            }
        } else {
            memcpy(d, a->data, sizeof(float) * a->comps * a->count);
        }
    }
}

Geometry* geometry_from_mesh(const Mesh* m) {
    Geometry* g = geometry_new();
    if (!g) return NULL;
    g->mesh = (Mesh*)m;
    g->mesh_borrowed = true;
    mesh_attrs_to_geo(g, m);
    return g;
}

Geometry* geometry_ref(Geometry* g) {
    if (g) g->refs++;
    return g;
}

static void free_curves(GeoCurves* c) {
    if (!c) return;
    free(c->offsets), free(c->co), free(c->cyclic);
    free(c);
}
static void free_points(GeoPoints* p) {
    if (!p) return;
    free(p->co);
    free(p);
}
static void free_instances(GeoInstances* in) {
    if (!in) return;
    for (int i = 0; i < in->ref_count; i++) geometry_unref(in->refs[i]);
    free(in->refs), free(in->xform), free(in->ref);
    free(in);
}
static void free_volume(GeoVolume* v) {
    if (!v) return;
    for (int i = 0; i < v->grid_count; i++) free(v->grids[i].data);
    free(v->grids);
    free(v);
}
static void free_mesh(Geometry* g) {
    if (g->mesh && !g->mesh_borrowed) {
        mesh_free(g->mesh);
        free(g->mesh);
    }
    g->mesh = NULL;
    g->mesh_borrowed = false;
}

void geometry_remove_component(Geometry* g, int comp) {
    if (!g) return;
    switch (comp) {
    case GEO_COMP_MESH: free_mesh(g); break;
    case GEO_COMP_CURVES: free_curves(g->curves), g->curves = NULL; break;
    case GEO_COMP_POINTS: free_points(g->points), g->points = NULL; break;
    case GEO_COMP_INSTANCES: free_instances(g->inst), g->inst = NULL; break;
    case GEO_COMP_VOLUME: free_volume(g->volume), g->volume = NULL; break;
    default: return;
    }
    attrs_free(&g->attrs[comp]);
}

void geometry_unref(Geometry* g) {
    if (!g || --g->refs > 0) return;
    for (int c = 0; c < GEO_COMP_COUNT; c++) geometry_remove_component(g, c);
    free(g);
}

void geometry_set_mesh(Geometry* g, Mesh* m) {
    geometry_remove_component(g, GEO_COMP_MESH);
    g->mesh = m;
    g->mesh_borrowed = false;
}

static Mesh* copy_mesh(const Mesh* m) {
    Mesh* c = calloc(1, sizeof *c);
    if (!c) return NULL;
    mesh_copy(c, m);
    if (c->attrs) { // the container's attributes are the ones that count
        mesh_attrs_free(c->attrs); // frees the struct too

        c->attrs = NULL;
    }
    return c;
}

static GeoCurves* copy_curves(const GeoCurves* s) {
    GeoCurves* c = calloc(1, sizeof *c);
    if (!c || !geo_curves_resize(c, s->curve_count, s->point_count)) {
        free_curves(c);
        return NULL;
    }
    memcpy(c->offsets, s->offsets, sizeof *c->offsets * (s->curve_count + 1));
    if (s->point_count) memcpy(c->co, s->co, sizeof *c->co * s->point_count);
    if (s->curve_count) memcpy(c->cyclic, s->cyclic, s->curve_count);
    return c;
}
static GeoPoints* copy_points(const GeoPoints* s) {
    GeoPoints* p = calloc(1, sizeof *p);
    if (!p || !geo_points_resize(p, s->count)) {
        free_points(p);
        return NULL;
    }
    if (s->count) memcpy(p->co, s->co, sizeof *p->co * s->count);
    return p;
}
static GeoInstances* copy_instances(const GeoInstances* s) {
    GeoInstances* in = calloc(1, sizeof *in);
    if (!in) return NULL;
    in->xform = malloc(sizeof *in->xform * (s->count ? s->count : 1));
    in->ref = malloc(sizeof *in->ref * (s->count ? s->count : 1));
    in->refs = malloc(sizeof *in->refs * (size_t)(s->ref_count ? s->ref_count : 1));
    if (!in->xform || !in->ref || !in->refs) {
        free_instances(in);
        return NULL;
    }
    in->count = s->count;
    if (s->count) memcpy(in->xform, s->xform, sizeof *in->xform * s->count), memcpy(in->ref, s->ref, sizeof *in->ref * s->count);
    for (int i = 0; i < s->ref_count; i++) in->refs[i] = geometry_ref(s->refs[i]);
    in->ref_count = s->ref_count;
    return in;
}
static GeoVolume* copy_volume(const GeoVolume* s) {
    GeoVolume* v = calloc(1, sizeof *v);
    if (!v) return NULL;
    for (int i = 0; i < s->grid_count; i++) {
        const GeoGrid* gr = &s->grids[i];
        if (!geo_volume_add_grid(v, gr->name, gr->res, gr->bmin, gr->bmax)) {
            free_volume(v);
            return NULL;
        }
        memcpy(v->grids[i].data, gr->data, sizeof(float) * (size_t)gr->res[0] * (size_t)gr->res[1] * (size_t)gr->res[2]);
    }
    return v;
}

Geometry* geometry_mutable(Geometry* g) {
    if (!g) return NULL;
    if (g->refs == 1) return g;
    Geometry* c = geometry_new();
    bool ok = c != NULL;
    if (ok && g->mesh) {
        c->mesh = g->mesh_borrowed ? g->mesh : copy_mesh(g->mesh);
        c->mesh_borrowed = g->mesh_borrowed;
        ok = c->mesh != NULL;
    }
    if (ok && g->curves) ok = (c->curves = copy_curves(g->curves)) != NULL;
    if (ok && g->points) ok = (c->points = copy_points(g->points)) != NULL;
    if (ok && g->inst) ok = (c->inst = copy_instances(g->inst)) != NULL;
    if (ok && g->volume) ok = (c->volume = copy_volume(g->volume)) != NULL;
    for (int k = 0; ok && k < GEO_COMP_COUNT; k++) ok = attrs_copy(&c->attrs[k], &g->attrs[k]);
    geometry_unref(g);
    if (!ok) {
        geometry_unref(c);
        return NULL;
    }
    return c;
}

Mesh* geometry_mesh_for_write(Geometry* g) {
    if (!g || !g->mesh) return NULL;
    if (g->mesh_borrowed) {
        Mesh* c = copy_mesh(g->mesh);
        if (!c) return NULL;
        g->mesh = c;
        g->mesh_borrowed = false;
    }
    return g->mesh;
}

GeoCurves* geometry_curves_ensure(Geometry* g) {
    if (g && !g->curves) {
        g->curves = calloc(1, sizeof *g->curves);
        if (g->curves && !geo_curves_resize(g->curves, 0, 0)) free_curves(g->curves), g->curves = NULL;
    }
    return g ? g->curves : NULL;
}
GeoPoints* geometry_points_ensure(Geometry* g) {
    if (g && !g->points) g->points = calloc(1, sizeof *g->points);
    return g ? g->points : NULL;
}
GeoInstances* geometry_instances_ensure(Geometry* g) {
    if (g && !g->inst) g->inst = calloc(1, sizeof *g->inst);
    return g ? g->inst : NULL;
}
GeoVolume* geometry_volume_ensure(Geometry* g) {
    if (g && !g->volume) g->volume = calloc(1, sizeof *g->volume);
    return g ? g->volume : NULL;
}

bool geo_curves_resize(GeoCurves* c, uint32_t curves, uint32_t points) {
    uint32_t* off = realloc(c->offsets, sizeof *off * (curves + 1));
    if (!off) return false;
    c->offsets = off;
    vec3* co = realloc(c->co, sizeof *co * (points ? points : 1));
    if (!co) return false;
    c->co = co;
    uint8_t* cy = realloc(c->cyclic, curves ? curves : 1);
    if (!cy) return false;
    c->cyclic = cy;
    for (uint32_t i = c->curve_count; i < curves; i++) cy[i] = 0;
    for (uint32_t i = c->point_count; i < points; i++) co[i] = v3(0, 0, 0);
    for (uint32_t i = c->curve_count + (c->curve_count ? 1 : 0); i <= curves; i++) off[i] = points;
    if (!c->curve_count) off[0] = 0;
    c->curve_count = curves;
    c->point_count = points;
    return true;
}

bool geo_points_resize(GeoPoints* p, uint32_t count) {
    vec3* co = realloc(p->co, sizeof *co * (count ? count : 1));
    if (!co) return false;
    for (uint32_t i = p->count; i < count; i++) co[i] = v3(0, 0, 0);
    p->co = co;
    p->count = count;
    return true;
}

int geo_instances_add_ref(GeoInstances* in, Geometry* g) {
    if (!g) return -1;
    for (int i = 0; i < in->ref_count; i++)
        if (in->refs[i] == g) return i; // the same geometry placed again
    Geometry** r = realloc(in->refs, sizeof *r * (size_t)(in->ref_count + 1));
    if (!r) return -1;
    in->refs = r;
    in->refs[in->ref_count] = geometry_ref(g);
    return in->ref_count++;
}

bool geo_instances_add(GeoInstances* in, int ref, mat4 xform) {
    if (ref < 0 || ref >= in->ref_count) return false;
    mat4* x = realloc(in->xform, sizeof *x * (in->count + 1));
    if (!x) return false;
    in->xform = x;
    int32_t* r = realloc(in->ref, sizeof *r * (in->count + 1));
    if (!r) return false;
    in->ref = r;
    in->xform[in->count] = xform;
    in->ref[in->count] = ref;
    in->count++;
    return true;
}

bool geo_volume_add_grid(GeoVolume* v, const char* name, const int res[3], vec3 bmin, vec3 bmax) {
    if (res[0] <= 0 || res[1] <= 0 || res[2] <= 0) return false;
    size_t n = (size_t)res[0] * (size_t)res[1] * (size_t)res[2];
    float* data = calloc(n, sizeof *data);
    GeoGrid* gr = data ? realloc(v->grids, sizeof *gr * (size_t)(v->grid_count + 1)) : NULL;
    if (!gr) {
        free(data);
        return false;
    }
    v->grids = gr;
    GeoGrid* g = &v->grids[v->grid_count++];
    memset(g, 0, sizeof *g);
    snprintf(g->name, sizeof g->name, "%s", name ? name : "density");
    memcpy(g->res, res, sizeof g->res);
    g->bmin = bmin;
    g->bmax = bmax;
    g->data = data;
    return true;
}

// ======================================================================================================================
// Types and domains
// ======================================================================================================================

static float luminance(const float* c) { return 0.2126f * c[0] + 0.7152f * c[1] + 0.0722f * c[2]; }

// One value of a type as 4 floats.
static void to_f4(int type, const void* in, uint32_t i, float out[4]) {
    switch (type) {
    case GEO_ATTR_FLOAT: out[0] = out[1] = out[2] = ((const float*)in)[i], out[3] = 1.0f; break;
    case GEO_ATTR_INT: out[0] = out[1] = out[2] = (float)((const int32_t*)in)[i], out[3] = 1.0f; break;
    case GEO_ATTR_BOOL: out[0] = out[1] = out[2] = ((const uint8_t*)in)[i] ? 1.0f : 0.0f, out[3] = 1.0f; break;
    case GEO_ATTR_VEC3: {
        const vec3* v = &((const vec3*)in)[i];
        out[0] = v->x, out[1] = v->y, out[2] = v->z, out[3] = 1.0f;
        break;
    }
    default: memcpy(out, (const float*)in + (size_t)i * 4, sizeof(float) * 4); break;
    }
}

// Blender's implicit conversions: a vector to a float is the average of its components, a color its luminance; a float
// to an integer drops the fraction (toward zero), to a boolean is "greater than zero"; a float to a vector fills the
// three components, to a color is gray with alpha 1.
static void from_f4(int src_type, const float v[4], int type, void* out, uint32_t i) {
    float s = src_type == GEO_ATTR_VEC3 ? (v[0] + v[1] + v[2]) / 3.0f : src_type == GEO_ATTR_COLOR ? luminance(v) : v[0];
    switch (type) {
    case GEO_ATTR_FLOAT: ((float*)out)[i] = s; break;
    case GEO_ATTR_INT: ((int32_t*)out)[i] = (int32_t)fmaxf(fminf(s, 2147483520.0f), -2147483520.0f); break;
    case GEO_ATTR_BOOL: ((uint8_t*)out)[i] = s > 0.0f; break;
    case GEO_ATTR_VEC3: ((vec3*)out)[i] = v3(v[0], v[1], v[2]); break;
    default: {
        float* o = (float*)out + (size_t)i * 4;
        o[0] = v[0], o[1] = v[1], o[2] = v[2], o[3] = src_type == GEO_ATTR_COLOR ? v[3] : 1.0f;
        break;
    }
    }
}

void geometry_attr_convert(int from_type, const void* in, int to_type, void* out, uint32_t count) {
    if (from_type == to_type) {
        memcpy(out, in, (size_t)count * (size_t)geometry_attr_type_size(from_type));
        return;
    }
    float v[4];
    for (uint32_t i = 0; i < count; i++) {
        to_f4(from_type, in, i, v);
        from_f4(from_type, v, to_type, out, i);
    }
}

// A mesh's edge index of each corner (the edge from the corner's vertex to the next one), by vertex pair. NULL without
// memory.
static uint32_t* corner_edges(const Mesh* m) {
    uint32_t ne = m->edge_count, cap = 16;
    while (cap < ne * 2 + 16) cap <<= 1;
    uint64_t* keys = malloc(sizeof *keys * cap);
    uint32_t* vals = malloc(sizeof *vals * cap);
    uint32_t* out = malloc(sizeof *out * (m->loop_count ? m->loop_count : 1));
    if (!keys || !vals || !out) {
        free(keys), free(vals), free(out);
        return NULL;
    }
    memset(keys, 0xff, sizeof *keys * cap);
    for (uint32_t e = 0; e < ne; e++) {
        uint32_t a = m->edges[e][0], b = m->edges[e][1];
        uint64_t k = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
        uint32_t h = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (cap - 1);
        while (keys[h] != UINT64_MAX && keys[h] != k) h = (h + 1) & (cap - 1);
        keys[h] = k;
        vals[h] = e;
    }
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t j = 0; j < n; j++) {
            uint32_t a = m->loops[s + j], b = m->loops[s + (j + 1) % n];
            uint64_t k = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
            uint32_t h = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (cap - 1);
            while (keys[h] != UINT64_MAX && keys[h] != k) h = (h + 1) & (cap - 1);
            out[s + j] = keys[h] == k ? vals[h] : 0;
        }
    }
    free(keys), free(vals);
    return out;
}

static uint32_t edge_vert(const Mesh* m, uint32_t e, int k) { return e < m->edge_count ? m->edges[e][k] : m->loose[e - m->edge_count][k]; }

// Values (4 floats each) of a mesh domain moved to another: sums and counts, then the rule.
static bool mesh_adapt(const Mesh* m, int from, int to, const float* in, float* out, int rule) {
    uint32_t nto = to == GEO_DOMAIN_POINT ? m->vert_count : to == GEO_DOMAIN_EDGE ? m->edge_count + m->loose_count : to == GEO_DOMAIN_FACE ? m->face_count : m->loop_count;
    float* cnt = calloc(nto ? nto : 1, sizeof *cnt);
    float* mn = malloc(sizeof *mn * (nto ? nto : 1)); // the smallest source (booleans: "all")
    uint32_t* ce = (from == GEO_DOMAIN_EDGE || to == GEO_DOMAIN_EDGE) ? corner_edges(m) : NULL;
    if (!cnt || !mn || ((from == GEO_DOMAIN_EDGE || to == GEO_DOMAIN_EDGE) && !ce)) {
        free(cnt), free(mn), free(ce);
        return false;
    }
    memset(out, 0, sizeof(float) * 4 * nto);
    for (uint32_t i = 0; i < nto; i++) mn[i] = 1e30f;
#define ADD(dst, src)                                                    \
    do {                                                                 \
        uint32_t d_ = (dst);                                             \
        const float* s_ = in + (size_t)(src) * 4;                        \
        for (int c_ = 0; c_ < 4; c_++) out[(size_t)d_ * 4 + c_] += s_[c_]; \
        cnt[d_] += 1.0f;                                                 \
        if (s_[0] < mn[d_]) mn[d_] = s_[0];                              \
    } while (0)
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        for (uint32_t j = 0; j < n; j++) {
            uint32_t l = s + j, v = m->loops[l], lp = s + (j + n - 1) % n;
            switch (from * GEO_DOMAIN_COUNT + to) {
            case GEO_DOMAIN_POINT * GEO_DOMAIN_COUNT + GEO_DOMAIN_FACE: ADD(f, v); break;
            case GEO_DOMAIN_POINT * GEO_DOMAIN_COUNT + GEO_DOMAIN_CORNER: ADD(l, v); break;
            case GEO_DOMAIN_FACE * GEO_DOMAIN_COUNT + GEO_DOMAIN_POINT: ADD(v, f); break;
            case GEO_DOMAIN_FACE * GEO_DOMAIN_COUNT + GEO_DOMAIN_CORNER: ADD(l, f); break;
            case GEO_DOMAIN_FACE * GEO_DOMAIN_COUNT + GEO_DOMAIN_EDGE: ADD(ce[l], f); break;
            case GEO_DOMAIN_CORNER * GEO_DOMAIN_COUNT + GEO_DOMAIN_POINT: ADD(v, l); break;
            case GEO_DOMAIN_CORNER * GEO_DOMAIN_COUNT + GEO_DOMAIN_FACE: ADD(f, l); break;
            case GEO_DOMAIN_CORNER * GEO_DOMAIN_COUNT + GEO_DOMAIN_EDGE: // the edge takes the corners at both its ends
                ADD(ce[l], l);
                ADD(ce[lp], l);
                break;
            case GEO_DOMAIN_EDGE * GEO_DOMAIN_COUNT + GEO_DOMAIN_FACE: ADD(f, ce[l]); break;
            case GEO_DOMAIN_EDGE * GEO_DOMAIN_COUNT + GEO_DOMAIN_CORNER: // the corner takes the two edges beside it
                ADD(l, ce[l]);
                ADD(l, ce[lp]);
                break;
            default: break;
            }
        }
    }
    uint32_t ne = m->edge_count + m->loose_count;
    for (uint32_t e = 0; e < ne; e++) { // point <-> edge
        uint32_t a = edge_vert(m, e, 0), b = edge_vert(m, e, 1);
        if (from == GEO_DOMAIN_POINT && to == GEO_DOMAIN_EDGE) {
            ADD(e, a);
            ADD(e, b);
        }
        if (from == GEO_DOMAIN_EDGE && to == GEO_DOMAIN_POINT) {
            ADD(a, e);
            ADD(b, e);
        }
    }
#undef ADD
    for (uint32_t i = 0; i < nto; i++) {
        float* o = out + (size_t)i * 4;
        if (cnt[i] <= 0.0f) { // nothing reaches it (a loose vertex): zero, alpha 1
            o[0] = o[1] = o[2] = 0.0f, o[3] = 1.0f;
            continue;
        }
        for (int c = 0; c < 4; c++) o[c] /= cnt[i];
        if (rule == 1) o[0] = o[1] = o[2] = mn[i] > 0.5f ? 1.0f : 0.0f; // all
        if (rule == 2) o[0] = o[1] = o[2] = o[0] > 0.0f ? 1.0f : 0.0f;  // any
    }
    free(cnt), free(mn), free(ce);
    return true;
}

bool geometry_domain_adapt(const Geometry* g, int comp, int from, int to, int type, const void* in, void* out) {
    uint32_t nfrom = geometry_domain_size(g, comp, from), nto = geometry_domain_size(g, comp, to);
    if (!geometry_comp_has_domain(comp, from) || !geometry_comp_has_domain(comp, to)) return false;
    if (from == to) {
        memcpy(out, in, (size_t)nto * (size_t)geometry_attr_type_size(type));
        return true;
    }
    float* a = malloc(sizeof(float) * 4 * (nfrom ? nfrom : 1));
    float* b = malloc(sizeof(float) * 4 * (nto ? nto : 1));
    if (!a || !b) {
        free(a), free(b);
        return false;
    }
    for (uint32_t i = 0; i < nfrom; i++) to_f4(type, in, i, a + (size_t)i * 4);
    // booleans: true on a face / edge / curve when all its sources are, on a point / corner when any is
    int rule = type != GEO_ATTR_BOOL ? 0 : (to == GEO_DOMAIN_FACE || to == GEO_DOMAIN_EDGE || to == GEO_DOMAIN_CURVE) ? 1 : 2;
    bool ok = true;
    if (comp == GEO_COMP_MESH && g->mesh) {
        ok = mesh_adapt(g->mesh, from, to, a, b, rule);
    } else if (comp == GEO_COMP_CURVES && g->curves) {
        const GeoCurves* c = g->curves;
        for (uint32_t k = 0; k < c->curve_count; k++) {
            uint32_t s = c->offsets[k], e = c->offsets[k + 1];
            if (from == GEO_DOMAIN_CURVE) { // each point takes its curve's value
                for (uint32_t p = s; p < e; p++) memcpy(b + (size_t)p * 4, a + (size_t)k * 4, sizeof(float) * 4);
            } else { // the curve takes its points' average (booleans: all)
                float acc[4] = { 0, 0, 0, 0 }, mn = 1e30f;
                for (uint32_t p = s; p < e; p++) {
                    for (int q = 0; q < 4; q++) acc[q] += a[(size_t)p * 4 + q];
                    mn = fminf(mn, a[(size_t)p * 4]);
                }
                float n = e > s ? (float)(e - s) : 1.0f;
                for (int q = 0; q < 4; q++) b[(size_t)k * 4 + q] = e > s ? acc[q] / n : (q == 3 ? 1.0f : 0.0f);
                if (rule == 1) b[(size_t)k * 4] = b[(size_t)k * 4 + 1] = b[(size_t)k * 4 + 2] = e > s && mn > 0.5f ? 1.0f : 0.0f;
            }
        }
    } else {
        ok = false;
    }
    if (ok) {
        float v[4];
        for (uint32_t i = 0; i < nto; i++) {
            memcpy(v, b + (size_t)i * 4, sizeof v);
            from_f4(type == GEO_ATTR_BOOL ? GEO_ATTR_FLOAT : type, v, type, out, i);
        }
    }
    free(a), free(b);
    return ok;
}

// The built-in positions of a component's points (instances: their origins).
static const vec3* builtin_positions(const Geometry* g, int comp, vec3** owned) {
    *owned = NULL;
    switch (comp) {
    case GEO_COMP_MESH: return g->mesh ? g->mesh->co : NULL;
    case GEO_COMP_CURVES: return g->curves ? g->curves->co : NULL;
    case GEO_COMP_POINTS: return g->points ? g->points->co : NULL;
    case GEO_COMP_INSTANCES: {
        if (!g->inst) return NULL;
        vec3* p = malloc(sizeof *p * (g->inst->count ? g->inst->count : 1));
        if (!p) return NULL;
        for (uint32_t i = 0; i < g->inst->count; i++) p[i] = v3(g->inst->xform[i].m[12], g->inst->xform[i].m[13], g->inst->xform[i].m[14]);
        *owned = p;
        return p;
    }
    default: return NULL;
    }
}

bool geometry_attr_read(const Geometry* g, int comp, const char* name, int domain, int type, void* out) {
    if (!g || !name || !geometry_comp_has_domain(comp, domain) || type < 0 || type >= GEO_ATTR_TYPE_COUNT) return false;
    const void* src = NULL;
    int sdom = 0, stype = 0;
    vec3* owned = NULL;
    if (strcmp(name, "position") == 0) {
        src = builtin_positions(g, comp, &owned);
        sdom = comp == GEO_COMP_INSTANCES ? GEO_DOMAIN_INSTANCE : GEO_DOMAIN_POINT;
        stype = GEO_ATTR_VEC3;
    } else {
        const GeoAttr* a = geometry_attr_find(g, comp, name);
        if (a) src = a->data, sdom = a->domain, stype = a->type;
    }
    if (!src) return false;
    bool ok = true;
    if (sdom == domain) {
        geometry_attr_convert(stype, src, type, out, geometry_domain_size(g, comp, domain));
    } else {
        // converted on its own domain first, then moved in the asked type (an integer read as a float averages exactly)
        uint32_t ns = geometry_domain_size(g, comp, sdom);
        void* tmp = malloc((size_t)(ns ? ns : 1) * (size_t)geometry_attr_type_size(type));
        if (tmp) geometry_attr_convert(stype, src, type, tmp, ns);
        ok = tmp && geometry_domain_adapt(g, comp, sdom, domain, type, tmp, out);
        free(tmp);
    }
    free(owned);
    return ok;
}

bool geometry_domain_positions(const Geometry* g, int comp, int domain, vec3* out) {
    if (comp == GEO_COMP_INSTANCES && domain == GEO_DOMAIN_INSTANCE) return geometry_attr_read(g, comp, "position", domain, GEO_ATTR_VEC3, out);
    return geometry_attr_read(g, comp, "position", domain, GEO_ATTR_VEC3, out);
}

// A uniform grid over points (the nearest point to a query).
typedef struct PtGrid {
    const vec3* p;
    uint32_t n;
    vec3 lo;
    float cell;
    int res[3];
    uint32_t* start; // cells + 1
    uint32_t* idx;
} PtGrid;

static bool grid_build(PtGrid* gr, const vec3* p, uint32_t n) {
    memset(gr, 0, sizeof *gr);
    gr->p = p;
    gr->n = n;
    if (!n) return true;
    vec3 lo = p[0], hi = p[0];
    for (uint32_t i = 1; i < n; i++) lo = v3_min(lo, p[i]), hi = v3_max(hi, p[i]);
    vec3 ext = v3_sub(hi, lo);
    float vol = fmaxf(ext.x, 1e-6f) * fmaxf(ext.y, 1e-6f) * fmaxf(ext.z, 1e-6f);
    float cell = cbrtf(vol / (float)n) * 1.5f;
    float mx = fmaxf(fmaxf(ext.x, ext.y), ext.z);
    if (cell < mx / 128.0f) cell = mx / 128.0f;
    if (cell <= 0.0f) cell = 1.0f;
    gr->lo = lo;
    gr->cell = cell;
    for (int k = 0; k < 3; k++) gr->res[k] = (int)((k == 0 ? ext.x : k == 1 ? ext.y : ext.z) / cell) + 1;
    size_t cells = (size_t)gr->res[0] * gr->res[1] * gr->res[2];
    gr->start = calloc(cells + 1, sizeof *gr->start);
    gr->idx = malloc(sizeof *gr->idx * n);
    if (!gr->start || !gr->idx) return false;
    for (uint32_t i = 0; i < n; i++) {
        int c[3] = { (int)((p[i].x - lo.x) / cell), (int)((p[i].y - lo.y) / cell), (int)((p[i].z - lo.z) / cell) };
        gr->start[((size_t)c[2] * gr->res[1] + c[1]) * gr->res[0] + c[0] + 1]++;
    }
    for (size_t c = 0; c < cells; c++) gr->start[c + 1] += gr->start[c];
    uint32_t* fill = malloc(sizeof *fill * cells);
    if (!fill) return false;
    memcpy(fill, gr->start, sizeof *fill * cells);
    for (uint32_t i = 0; i < n; i++) {
        int c[3] = { (int)((p[i].x - lo.x) / cell), (int)((p[i].y - lo.y) / cell), (int)((p[i].z - lo.z) / cell) };
        gr->idx[fill[((size_t)c[2] * gr->res[1] + c[1]) * gr->res[0] + c[0]]++] = i;
    }
    free(fill);
    return true;
}

static uint32_t grid_nearest(const PtGrid* gr, vec3 q) {
    if (!gr->n) return UINT32_MAX;
    float qv[3] = { q.x, q.y, q.z }, lo[3] = { gr->lo.x, gr->lo.y, gr->lo.z };
    int c[3];
    for (int k = 0; k < 3; k++) { // the query's cell, clamped into the grid
        int ci = (int)floorf((qv[k] - lo[k]) / gr->cell);
        c[k] = ci < 0 ? 0 : ci >= gr->res[k] ? gr->res[k] - 1 : ci;
    }
    uint32_t best = UINT32_MAX;
    float bd = 1e30f;
    int maxr = gr->res[0] + gr->res[1] + gr->res[2] + 2;
    for (int r = 0; r <= maxr; r++) {
        // the ring r around c; stop once no point outside the cells searched can be nearer than the one found
        for (int z = c[2] - r; z <= c[2] + r; z++)
            for (int y = c[1] - r; y <= c[1] + r; y++)
                for (int x = c[0] - r; x <= c[0] + r; x++) {
                    if (abs(x - c[0]) != r && abs(y - c[1]) != r && abs(z - c[2]) != r) continue;
                    if (x < 0 || y < 0 || z < 0 || x >= gr->res[0] || y >= gr->res[1] || z >= gr->res[2]) continue;
                    size_t cell = ((size_t)z * gr->res[1] + y) * gr->res[0] + x;
                    for (uint32_t k = gr->start[cell]; k < gr->start[cell + 1]; k++) {
                        uint32_t i = gr->idx[k];
                        vec3 d = v3_sub(gr->p[i], q);
                        float dd = v3_dot(d, d);
                        if (dd < bd || (dd == bd && i < best)) bd = dd, best = i;
                    }
                }
        if (best == UINT32_MAX) continue;
        float bound = 1e30f; // the distance from q to the cells not searched yet (inside the grid)
        for (int k = 0; k < 3; k++) {
            if (c[k] - r > 0) bound = fminf(bound, qv[k] - (lo[k] + (float)(c[k] - r) * gr->cell));
            if (c[k] + r < gr->res[k] - 1) bound = fminf(bound, lo[k] + (float)(c[k] + r + 1) * gr->cell - qv[k]);
        }
        if (bound >= 1e29f || sqrtf(bd) <= bound) break;
    }
    return best;
}

bool geometry_attr_transfer(Geometry* dst, int comp, const Geometry* src, int src_comp, const char* name, int domain, bool nearest) {
    const GeoAttr* a = geometry_attr_find(src, src_comp, name);
    if (!a || !geometry_comp_has_domain(comp, domain)) return false;
    int type = a->type, sdom = a->domain;
    uint32_t ns = geometry_domain_size(src, src_comp, sdom), nd = geometry_domain_size(dst, comp, domain);
    int sz = geometry_attr_type_size(type);
    char* tmp = malloc((size_t)(nd ? nd : 1) * (size_t)sz);
    if (!tmp) return false;
    memset(tmp, 0, (size_t)(nd ? nd : 1) * (size_t)sz);
    bool ok = true;
    if (!nearest) { // by index: the i-th element takes the i-th value (the ones past the end: zero)
        for (uint32_t i = 0; i < nd && i < ns; i++) memcpy(tmp + (size_t)i * sz, (const char*)a->data + (size_t)i * sz, (size_t)sz);
    } else {
        vec3* sp = malloc(sizeof *sp * (ns ? ns : 1));
        vec3* dp = malloc(sizeof *dp * (nd ? nd : 1));
        PtGrid gr;
        ok = sp && dp && geometry_domain_positions(src, src_comp, sdom, sp) && geometry_domain_positions(dst, comp, domain, dp) && grid_build(&gr, sp, ns);
        for (uint32_t i = 0; ok && i < nd; i++) {
            uint32_t k = grid_nearest(&gr, dp[i]);
            if (k != UINT32_MAX) memcpy(tmp + (size_t)i * sz, (const char*)a->data + (size_t)k * sz, (size_t)sz);
        }
        if (sp && dp) free(gr.start), free(gr.idx);
        free(sp), free(dp);
    }
    void* out = ok ? geometry_attr_ensure(dst, comp, name, domain, type) : NULL;
    if (out) memcpy(out, tmp, (size_t)nd * (size_t)sz);
    free(tmp);
    return out != NULL;
}

// ======================================================================================================================
// The mesh that leaves the tree
// ======================================================================================================================

// One geometry's parts (moved by xf) into the builder; the mesh's point / corner / face attributes into the lists
// (named, 4 floats per element, in the builder's order).
typedef struct OutAttr {
    char name[GEO_ATTR_NAME_LEN];
    uint8_t domain, type; // MeshAttrDomain, GeoAttrType (the widest seen)
    float* v;             // 4 floats per element
    uint32_t n, cap;
} OutAttr;
typedef struct OutAttrs {
    OutAttr* a;
    int count, cap;
    bool failed;
} OutAttrs;

static OutAttr* out_attr(OutAttrs* oa, const char* name, int mdomain, int type) {
    for (int i = 0; i < oa->count; i++)
        if (strcmp(oa->a[i].name, name) == 0 && oa->a[i].domain == mdomain) {
            if (type > oa->a[i].type) oa->a[i].type = (uint8_t)type;
            return &oa->a[i];
        }
    if (oa->count >= oa->cap) {
        int cap = oa->cap ? oa->cap * 2 : 8;
        OutAttr* na = realloc(oa->a, sizeof *na * (size_t)cap);
        if (!na) {
            oa->failed = true;
            return NULL;
        }
        oa->a = na;
        oa->cap = cap;
    }
    OutAttr* o = &oa->a[oa->count++];
    memset(o, 0, sizeof *o);
    snprintf(o->name, sizeof o->name, "%s", name);
    o->domain = (uint8_t)mdomain;
    o->type = (uint8_t)type;
    return o;
}
// Values at element `at` .. at + n (zero where an element has none).
static void out_attr_put(OutAttrs* oa, OutAttr* o, uint32_t at, const float* v4, uint32_t n) {
    uint32_t need = at + n;
    if (need > o->cap) {
        uint32_t cap = o->cap ? o->cap : 64;
        while (cap < need) cap *= 2;
        float* nv = realloc(o->v, sizeof(float) * 4 * cap);
        if (!nv) {
            oa->failed = true;
            return;
        }
        memset(nv + (size_t)o->cap * 4, 0, sizeof(float) * 4 * (cap - o->cap));
        o->v = nv;
        o->cap = cap;
    }
    memcpy(o->v + (size_t)at * 4, v4, sizeof(float) * 4 * n);
    if (need > o->n) o->n = need;
}

static void realize(const Geometry* g, mat4 xf, MeshBuild* b, OutAttrs* oa, int depth) {
    if (!g || depth > 16) return;
    uint32_t v0 = b->nv, f0 = b->nf, l0 = b->nl;
    const Mesh* m = g->mesh;
    if (m) {
        for (uint32_t v = 0; v < m->vert_count; v++) mb_vert(b, mat4_mul_point(xf, m->co[v]));
        uint32_t tmp[64];
        for (uint32_t f = 0; f < m->face_count; f++) {
            uint32_t s = m->face_start[f], n = m->face_size[f];
            uint32_t* vv = n <= 64 ? tmp : malloc(sizeof *vv * n);
            if (!vv) {
                b->failed = true;
                return;
            }
            for (uint32_t k = 0; k < n; k++) vv[k] = v0 + m->loops[s + k];
            mb_face(b, vv, m->uv ? (const float (*)[2])(m->uv + s) : NULL, n, m->face_mat ? m->face_mat[f] : 0, m->fflag ? m->fflag[f] : 0);
            if (vv != tmp) free(vv);
        }
        for (uint32_t e = 0; e < m->loose_count; e++) mb_loose(b, v0 + m->loose[e][0], v0 + m->loose[e][1]);
        const GeoAttrs* at = &g->attrs[GEO_COMP_MESH];
        for (int i = 0; i < at->count; i++) {
            const GeoAttr* a = &at->items[i];
            if (a->domain == GEO_DOMAIN_EDGE || a->count != geometry_domain_size(g, GEO_COMP_MESH, a->domain)) continue; // a mesh has no edge attributes
            int md = a->domain == GEO_DOMAIN_POINT ? MESH_ATTR_POINT : a->domain == GEO_DOMAIN_CORNER ? MESH_ATTR_CORNER : MESH_ATTR_FACE;
            uint32_t at0 = md == MESH_ATTR_POINT ? v0 : md == MESH_ATTR_CORNER ? l0 : f0;
            if (a->name[0] == '.') continue; // the nodes' anonymous attributes (Blender's hidden ones) stay in the tree
            OutAttr* o = out_attr(oa, a->name, md, a->type);
            float* v4 = malloc(sizeof(float) * 4 * (a->count ? a->count : 1));
            if (!o || !v4) {
                free(v4);
                oa->failed = true;
                continue;
            }
            for (uint32_t k = 0; k < a->count; k++) to_f4(a->type, a->data, k, v4 + (size_t)k * 4);
            out_attr_put(oa, o, at0, v4, a->count);
            free(v4);
        }
    }
    if (g->curves) { // poly lines as loose edges
        const GeoCurves* c = g->curves;
        uint32_t p0 = b->nv;
        for (uint32_t p = 0; p < c->point_count; p++) mb_vert(b, mat4_mul_point(xf, c->co[p]));
        for (uint32_t k = 0; k < c->curve_count; k++) {
            uint32_t s = c->offsets[k], e = c->offsets[k + 1];
            for (uint32_t p = s; p + 1 < e; p++) mb_loose(b, p0 + p, p0 + p + 1);
            if (c->cyclic[k] && e - s > 2) mb_loose(b, p0 + e - 1, p0 + s);
        }
    }
    if (g->points) // loose vertices
        for (uint32_t p = 0; p < g->points->count; p++) mb_vert(b, mat4_mul_point(xf, g->points->co[p]));
    if (g->inst)
        for (uint32_t i = 0; i < g->inst->count; i++) {
            int r = g->inst->ref[i];
            if (r >= 0 && r < g->inst->ref_count) realize(g->inst->refs[r], mat4_mul(xf, g->inst->xform[i]), b, oa, depth + 1);
        }
}

bool geometry_to_mesh(const Geometry* g, Mesh* out) {
    memset(out, 0, sizeof *out);
    MeshBuild b;
    const Mesh* like = g ? g->mesh : NULL;
    mb_init(&b, like, false, like ? like->vert_count : 0, like ? like->face_count : 0, like ? like->loop_count : 0);
    OutAttrs oa = { 0 };
    realize(g, mat4_identity(), &b, &oa, 0);
    bool ok = !oa.failed;
    if (ok) ok = mb_finish(&b, out);
    else mb_free(&b);
    for (int i = 0; ok && i < oa.count; i++) {
        OutAttr* o = &oa.a[i];
        int comps = o->type == GEO_ATTR_VEC3 ? 3 : o->type == GEO_ATTR_COLOR ? 4 : 1;
        uint32_t n = mesh_attr_domain_count(out, o->domain);
        float* d = mesh_attr_ensure(out, o->name, o->domain, comps, o->type == GEO_ATTR_COLOR);
        if (!d) continue;
        for (uint32_t k = 0; k < n && k < o->n; k++) memcpy(d + (size_t)k * comps, o->v + (size_t)k * 4, sizeof(float) * comps);
        mesh_attr_changed(out, o->name);
    }
    for (int i = 0; i < oa.count; i++) free(oa.a[i].v);
    free(oa.a);
    return ok;
}

// ======================================================================================================================
// Text form: "geometry" then per component a header and its arrays, then its attributes; floats as %.9g (exact)
// ======================================================================================================================

#define PER_LINE 24

static void write_floats(FILE* f, const char* tag, const float* v, size_t n) {
    for (size_t i = 0; i < n; i += PER_LINE) {
        fprintf(f, "%s", tag);
        for (size_t k = i; k < n && k < i + PER_LINE; k++) fprintf(f, " %.9g", v[k]);
        fputc('\n', f);
    }
}
static void write_u32(FILE* f, const char* tag, const uint32_t* v, size_t n) {
    for (size_t i = 0; i < n; i += PER_LINE) {
        fprintf(f, "%s", tag);
        for (size_t k = i; k < n && k < i + PER_LINE; k++) fprintf(f, " %u", v[k]);
        fputc('\n', f);
    }
}
static void write_attrs(FILE* f, const GeoAttrs* a) {
    fprintf(f, "gattrs %d\n", a->count);
    for (int i = 0; i < a->count; i++) {
        const GeoAttr* at = &a->items[i];
        fprintf(f, "gattr %d %d %u %s\n", at->domain, at->type, at->count, at->name);
        size_t n = (size_t)at->count;
        if (at->type == GEO_ATTR_INT || at->type == GEO_ATTR_BOOL) {
            uint32_t* u = malloc(sizeof *u * (n ? n : 1));
            if (!u) continue;
            for (size_t k = 0; k < n; k++) u[k] = at->type == GEO_ATTR_INT ? (uint32_t)((const int32_t*)at->data)[k] : ((const uint8_t*)at->data)[k];
            write_u32(f, "gi", u, n);
            free(u);
        } else {
            write_floats(f, "gf", at->data, n * (size_t)geometry_attr_type_comps(at->type));
        }
    }
}

void geometry_write(FILE* f, const Geometry* g) {
    fprintf(f, "geometry %d %d %d %d %d\n", g->mesh != NULL, g->curves != NULL, g->points != NULL, g->inst != NULL, g->volume != NULL);
    if (g->mesh) {
        const Mesh* m = g->mesh;
        fprintf(f, "gmesh %u %u %u %u %d\n", m->vert_count, m->face_count, m->loop_count, m->loose_count, m->uv && !m->no_uv);
        write_floats(f, "gf", (const float*)m->co, (size_t)m->vert_count * 3);
        write_u32(f, "gi", m->face_size, m->face_count);
        write_u32(f, "gi", m->loops, m->loop_count);
        if (m->loose_count) write_u32(f, "gi", (const uint32_t*)m->loose, (size_t)m->loose_count * 2);
        if (m->uv && !m->no_uv) write_floats(f, "gf", (const float*)m->uv, (size_t)m->loop_count * 2);
        uint32_t* mats = malloc(sizeof *mats * (m->face_count ? m->face_count : 1));
        if (mats) {
            for (uint32_t k = 0; k < m->face_count; k++) mats[k] = m->face_mat ? m->face_mat[k] : 0;
            write_u32(f, "gi", mats, m->face_count);
            free(mats);
        }
    }
    if (g->curves) {
        const GeoCurves* c = g->curves;
        fprintf(f, "gcurves %u %u\n", c->curve_count, c->point_count);
        write_u32(f, "gi", c->offsets, (size_t)c->curve_count + 1);
        write_floats(f, "gf", (const float*)c->co, (size_t)c->point_count * 3);
        uint32_t* cy = malloc(sizeof *cy * (c->curve_count ? c->curve_count : 1));
        if (cy) {
            for (uint32_t k = 0; k < c->curve_count; k++) cy[k] = c->cyclic[k];
            write_u32(f, "gi", cy, c->curve_count);
            free(cy);
        }
    }
    if (g->points) {
        fprintf(f, "gpoints %u\n", g->points->count);
        write_floats(f, "gf", (const float*)g->points->co, (size_t)g->points->count * 3);
    }
    if (g->inst) {
        const GeoInstances* in = g->inst;
        fprintf(f, "ginst %u %d\n", in->count, in->ref_count);
        for (int r = 0; r < in->ref_count; r++) geometry_write(f, in->refs[r]);
        write_floats(f, "gf", (const float*)in->xform, (size_t)in->count * 16);
        write_u32(f, "gi", (const uint32_t*)in->ref, in->count);
    }
    if (g->volume) {
        fprintf(f, "gvolume %d\n", g->volume->grid_count);
        for (int i = 0; i < g->volume->grid_count; i++) {
            const GeoGrid* gr = &g->volume->grids[i];
            fprintf(f, "ggrid %d %d %d %.9g %.9g %.9g %.9g %.9g %.9g %s\n", gr->res[0], gr->res[1], gr->res[2], gr->bmin.x, gr->bmin.y,
                    gr->bmin.z, gr->bmax.x, gr->bmax.y, gr->bmax.z, gr->name);
            write_floats(f, "gf", gr->data, (size_t)gr->res[0] * gr->res[1] * gr->res[2]);
        }
    }
    for (int c = 0; c < GEO_COMP_COUNT; c++)
        if (geometry_has(g, c)) write_attrs(f, &g->attrs[c]);
    fprintf(f, "geometryend\n");
}

typedef struct Reader {
    bool (*next)(void* user, char* out, size_t cap);
    void* user;
    char line[1 << 14];
    char* p;      // the rest of the current number line
    char tag[4];  // its tag
    bool bad;
} Reader;

static bool rd_line(Reader* r) {
    if (!r->next(r->user, r->line, sizeof r->line)) {
        r->bad = true;
        return false;
    }
    return true;
}
// The next number of a run of "gf" / "gi" lines.
static char* rd_num(Reader* r, const char* tag) {
    for (;;) {
        if (r->p) {
            while (*r->p == ' ') r->p++;
            if (*r->p && *r->p != '\n' && *r->p != '\r') return r->p;
            r->p = NULL;
        }
        if (!rd_line(r) || strncmp(r->line, tag, 2) != 0 || r->line[2] != ' ') {
            r->bad = true;
            return NULL;
        }
        r->p = r->line + 2;
    }
}
static bool rd_floats(Reader* r, float* out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char* q = rd_num(r, "gf");
        if (!q) return false;
        char* e;
        out[i] = strtof(q, &e);
        if (e == q) return (r->bad = true), false;
        r->p = e;
    }
    r->p = NULL; // a run ends with its last line
    return true;
}
static bool rd_u32(Reader* r, uint32_t* out, size_t n) {
    for (size_t i = 0; i < n; i++) {
        char* q = rd_num(r, "gi");
        if (!q) return false;
        char* e;
        out[i] = (uint32_t)strtoul(q, &e, 10);
        if (e == q) return (r->bad = true), false;
        r->p = e;
    }
    r->p = NULL;
    return true;
}

static bool rd_attrs(Reader* r, Geometry* g, int comp) {
    int n = 0;
    if (!rd_line(r) || sscanf(r->line, "gattrs %d", &n) != 1 || n < 0 || n > 100000) return false;
    for (int i = 0; i < n; i++) {
        int dom = 0, type = 0, used = 0;
        unsigned count = 0;
        if (!rd_line(r) || sscanf(r->line, "gattr %d %d %u %n", &dom, &type, &count, &used) != 3 || used <= 0) return false;
        char name[GEO_ATTR_NAME_LEN];
        snprintf(name, sizeof name, "%s", r->line + used);
        size_t nl = strlen(name);
        while (nl && (name[nl - 1] == '\n' || name[nl - 1] == '\r')) name[--nl] = 0;
        if (count != geometry_domain_size(g, comp, dom)) return false;
        void* d = geometry_attr_ensure(g, comp, name, dom, type);
        if (!d) return false;
        if (type == GEO_ATTR_INT || type == GEO_ATTR_BOOL) {
            uint32_t* u = malloc(sizeof *u * (count ? count : 1));
            if (!u || !rd_u32(r, u, count)) {
                free(u);
                return false;
            }
            for (unsigned k = 0; k < count; k++) {
                if (type == GEO_ATTR_INT) ((int32_t*)d)[k] = (int32_t)u[k];
                else ((uint8_t*)d)[k] = u[k] != 0;
            }
            free(u);
        } else if (!rd_floats(r, d, (size_t)count * (size_t)geometry_attr_type_comps(type))) {
            return false;
        }
    }
    return true;
}

static Geometry* rd_geometry(Reader* r, int depth) {
    int has[5] = { 0 };
    if (depth > 16 || !rd_line(r) || sscanf(r->line, "geometry %d %d %d %d %d", &has[0], &has[1], &has[2], &has[3], &has[4]) != 5) return NULL;
    Geometry* g = geometry_new();
    if (!g) return NULL;
    bool ok = true;
    if (has[0]) {
        unsigned nv = 0, nf = 0, nl = 0, nloose = 0;
        int uv = 0;
        ok = rd_line(r) && sscanf(r->line, "gmesh %u %u %u %u %d", &nv, &nf, &nl, &nloose, &uv) == 5;
        Mesh* m = ok ? calloc(1, sizeof *m) : NULL;
        vec3* co = ok ? malloc(sizeof *co * (nv ? nv : 1)) : NULL;
        uint32_t* fs = ok ? malloc(sizeof *fs * (nf ? nf : 1)) : NULL;
        uint32_t* lp = ok ? malloc(sizeof *lp * (nl ? nl : 1)) : NULL;
        uint32_t* ls = ok ? malloc(sizeof *ls * (nloose ? nloose * 2 : 1)) : NULL;
        float(*uvs)[2] = ok ? malloc(sizeof *uvs * (nl ? nl : 1)) : NULL;
        uint32_t* mats = ok ? malloc(sizeof *mats * (nf ? nf : 1)) : NULL;
        ok = m && co && fs && lp && ls && uvs && mats && rd_floats(r, (float*)co, (size_t)nv * 3) && rd_u32(r, fs, nf) && rd_u32(r, lp, nl) &&
             (!nloose || rd_u32(r, ls, (size_t)nloose * 2)) && (!uv || rd_floats(r, (float*)uvs, (size_t)nl * 2)) && rd_u32(r, mats, nf);
        uint32_t sum = 0;
        for (uint32_t f = 0; ok && f < nf; f++) sum += fs[f], ok = fs[f] >= 3;
        ok = ok && sum == nl;
        for (uint32_t l = 0; ok && l < nl; l++) ok = lp[l] < nv;
        if (ok) {
            mesh_reset(m);
            for (uint32_t v = 0; v < nv; v++) mesh_add_vert(m, co[v]);
            uint32_t at = 0;
            for (uint32_t f = 0; f < nf; f++) {
                mesh_add_face_uv(m, lp + at, uv ? (const float (*)[2])(uvs + at) : NULL, fs[f]);
                if (m->face_mat) m->face_mat[f] = (uint16_t)mats[f];
                at += fs[f];
            }
            for (uint32_t e = 0; e < nloose; e++) mesh_add_loose_edge(m, ls[e * 2], ls[e * 2 + 1]);
            m->no_uv = !uv;
            mesh_rebuild(m);
            if (m->attrs) mesh_attrs_free(m->attrs), m->attrs = NULL;
            g->mesh = m;
        } else if (m) {
            free(m);
        }
        free(co), free(fs), free(lp), free(ls), free(uvs), free(mats);
    }
    if (ok && has[1]) {
        unsigned nc = 0, np = 0;
        GeoCurves* c = NULL;
        ok = rd_line(r) && sscanf(r->line, "gcurves %u %u", &nc, &np) == 2 && (c = geometry_curves_ensure(g)) && geo_curves_resize(c, nc, np) &&
             rd_u32(r, c->offsets, (size_t)nc + 1) && rd_floats(r, (float*)c->co, (size_t)np * 3);
        uint32_t* cy = ok ? malloc(sizeof *cy * (nc ? nc : 1)) : NULL;
        ok = ok && cy && rd_u32(r, cy, nc);
        for (uint32_t k = 0; ok && k < nc; k++) c->cyclic[k] = cy[k] != 0, ok = c->offsets[k] <= c->offsets[k + 1];
        ok = ok && c->offsets[0] == 0 && c->offsets[nc] == np;
        free(cy);
    }
    if (ok && has[2]) {
        unsigned np = 0;
        GeoPoints* p = NULL;
        ok = rd_line(r) && sscanf(r->line, "gpoints %u", &np) == 1 && (p = geometry_points_ensure(g)) && geo_points_resize(p, np) &&
             rd_floats(r, (float*)p->co, (size_t)np * 3);
    }
    if (ok && has[3]) {
        unsigned n = 0;
        int nr = 0;
        GeoInstances* in = NULL;
        ok = rd_line(r) && sscanf(r->line, "ginst %u %d", &n, &nr) == 2 && nr >= 0 && (in = geometry_instances_ensure(g));
        for (int k = 0; ok && k < nr; k++) {
            Geometry* sub = rd_geometry(r, depth + 1);
            ok = sub && geo_instances_add_ref(in, sub) == k;
            geometry_unref(sub);
        }
        float* xf = ok ? malloc(sizeof(float) * 16 * (n ? n : 1)) : NULL;
        uint32_t* rf = ok ? malloc(sizeof *rf * (n ? n : 1)) : NULL;
        ok = ok && xf && rf && rd_floats(r, xf, (size_t)n * 16) && rd_u32(r, rf, n);
        for (unsigned k = 0; ok && k < n; k++) {
            mat4 m;
            memcpy(m.m, xf + (size_t)k * 16, sizeof m.m);
            ok = geo_instances_add(in, (int)rf[k], m);
        }
        free(xf), free(rf);
    }
    if (ok && has[4]) {
        int ng = 0;
        GeoVolume* v = NULL;
        ok = rd_line(r) && sscanf(r->line, "gvolume %d", &ng) == 1 && ng >= 0 && (v = geometry_volume_ensure(g));
        for (int k = 0; ok && k < ng; k++) {
            int res[3];
            vec3 lo, hi;
            int used = 0;
            ok = rd_line(r) && sscanf(r->line, "ggrid %d %d %d %f %f %f %f %f %f %n", &res[0], &res[1], &res[2], &lo.x, &lo.y, &lo.z, &hi.x, &hi.y,
                                      &hi.z, &used) == 9;
            char name[GEO_GRID_NAME_LEN] = "";
            if (ok) {
                snprintf(name, sizeof name, "%s", r->line + used);
                size_t nl = strlen(name);
                while (nl && (name[nl - 1] == '\n' || name[nl - 1] == '\r')) name[--nl] = 0;
            }
            ok = ok && res[0] > 0 && res[1] > 0 && res[2] > 0 && (size_t)res[0] * res[1] * res[2] < ((size_t)1 << 31) &&
                 geo_volume_add_grid(v, name, res, lo, hi) && rd_floats(r, v->grids[k].data, (size_t)res[0] * res[1] * res[2]);
        }
    }
    for (int c = 0; ok && c < GEO_COMP_COUNT; c++)
        if (has[c]) ok = rd_attrs(r, g, c);
    ok = ok && rd_line(r) && strncmp(r->line, "geometryend", 11) == 0;
    if (!ok) {
        geometry_unref(g);
        return NULL;
    }
    return g;
}

Geometry* geometry_read(bool (*next_line)(void* user, char* out, size_t cap), void* user) {
    Reader* r = calloc(1, sizeof *r);
    if (!r) return NULL;
    r->next = next_line;
    r->user = user;
    Geometry* g = rd_geometry(r, 0);
    free(r);
    return g;
}

// ======================================================================================================================
// Transform and join (the nodes Transform Geometry and Join Geometry)
// ======================================================================================================================

bool geometry_transform(Geometry* g, mat4 m) {
    if (!g) return false;
    if (g->mesh) {
        Mesh* me = geometry_mesh_for_write(g);
        if (!me) return false;
        for (uint32_t v = 0; v < me->vert_count; v++) me->co[v] = mat4_mul_point(m, me->co[v]);
        mesh_update_positions(me);
    }
    if (g->curves)
        for (uint32_t p = 0; p < g->curves->point_count; p++) g->curves->co[p] = mat4_mul_point(m, g->curves->co[p]);
    if (g->points)
        for (uint32_t p = 0; p < g->points->count; p++) g->points->co[p] = mat4_mul_point(m, g->points->co[p]);
    if (g->inst)
        for (uint32_t i = 0; i < g->inst->count; i++) g->inst->xform[i] = mat4_mul(m, g->inst->xform[i]);
    if (g->volume)
        for (int i = 0; i < g->volume->grid_count; i++) {
            GeoGrid* gr = &g->volume->grids[i];
            vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
            for (int k = 0; k < 8; k++) {
                vec3 c = v3(k & 1 ? gr->bmax.x : gr->bmin.x, k & 2 ? gr->bmax.y : gr->bmin.y, k & 4 ? gr->bmax.z : gr->bmin.z);
                c = mat4_mul_point(m, c);
                lo = v3_min(lo, c), hi = v3_max(hi, c);
            }
            gr->bmin = lo, gr->bmax = hi;
        }
    return true;
}

static int type_rank(int type) {
    static const int r[GEO_ATTR_TYPE_COUNT] = { 2, 1, 0, 3, 4 }; // float, int, bool, vector, color
    return type >= 0 && type < GEO_ATTR_TYPE_COUNT ? r[type] : 0;
}

// The attributes of one component over the parts: name, the first part's domain, the widest type.
typedef struct JoinAttr {
    char name[GEO_ATTR_NAME_LEN];
    int domain, type;
} JoinAttr;

static int join_attrs_of(Geometry* const* parts, int n, int comp, JoinAttr** out) {
    int count = 0, cap = 0;
    JoinAttr* a = NULL;
    for (int p = 0; p < n; p++) {
        if (!parts[p]) continue;
        const GeoAttrs* at = &parts[p]->attrs[comp];
        for (int i = 0; i < at->count; i++) {
            const GeoAttr* x = &at->items[i];
            if (x->count != geometry_domain_size(parts[p], comp, x->domain)) continue;
            int k = 0;
            while (k < count && strcmp(a[k].name, x->name) != 0) k++;
            if (k == count) {
                if (count >= cap) {
                    cap = cap ? cap * 2 : 8;
                    JoinAttr* na = realloc(a, sizeof *na * (size_t)cap);
                    if (!na) break;
                    a = na;
                }
                snprintf(a[count].name, sizeof a[count].name, "%s", x->name);
                a[count].domain = x->domain;
                a[count].type = x->type;
                count++;
            } else if (type_rank(x->type) > type_rank(a[k].type)) {
                a[k].type = x->type;
            }
        }
    }
    *out = a;
    return count;
}

// The joined component's attributes: each part's values (read on the joined domain and type) at its offset; edges
// through their vertex pairs (edge_map: per part, its edge -> the joined edge).
static bool join_fill_attrs(Geometry* out, Geometry* const* parts, int n, int comp, const uint32_t (*offset)[GEO_DOMAIN_COUNT],
                            uint32_t* const* edge_map) {
    JoinAttr* ja = NULL;
    int na = join_attrs_of(parts, n, comp, &ja);
    bool ok = true;
    for (int k = 0; ok && k < na; k++) {
        int sz = geometry_attr_type_size(ja[k].type);
        char* dst = geometry_attr_ensure(out, comp, ja[k].name, ja[k].domain, ja[k].type);
        if (!dst) {
            ok = false;
            break;
        }
        for (int p = 0; p < n; p++) {
            uint32_t cnt = parts[p] ? geometry_domain_size(parts[p], comp, ja[k].domain) : 0;
            if (!cnt) continue;
            char* tmp = malloc((size_t)cnt * (size_t)sz);
            if (!tmp) {
                ok = false;
                break;
            }
            if (geometry_attr_read(parts[p], comp, ja[k].name, ja[k].domain, ja[k].type, tmp)) {
                if (comp == GEO_COMP_MESH && ja[k].domain == GEO_DOMAIN_EDGE) {
                    for (uint32_t e = 0; edge_map && edge_map[p] && e < cnt; e++)
                        if (edge_map[p][e] != UINT32_MAX) memcpy(dst + (size_t)edge_map[p][e] * sz, tmp + (size_t)e * sz, (size_t)sz);
                } else {
                    memcpy(dst + (size_t)offset[p][ja[k].domain] * sz, tmp, (size_t)cnt * (size_t)sz);
                }
            }
            free(tmp);
        }
    }
    free(ja);
    return ok;
}

// The joined mesh's edge index of each of a part's edges (by its vertex pair moved by the part's vertex offset).
static uint32_t* map_edges(const Mesh* joined, const Mesh* part, uint32_t voff) {
    uint32_t ne = joined->edge_count + joined->loose_count, cap = 16;
    while (cap < ne * 2 + 16) cap <<= 1;
    uint64_t* keys = malloc(sizeof *keys * cap);
    uint32_t* vals = malloc(sizeof *vals * cap);
    uint32_t pn = part->edge_count + part->loose_count;
    uint32_t* map = malloc(sizeof *map * (pn ? pn : 1));
    if (!keys || !vals || !map) {
        free(keys), free(vals), free(map);
        return NULL;
    }
    memset(keys, 0xff, sizeof *keys * cap);
    for (uint32_t e = 0; e < ne; e++) {
        uint32_t a = edge_vert(joined, e, 0), b = edge_vert(joined, e, 1);
        uint64_t k = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
        uint32_t h = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (cap - 1);
        while (keys[h] != UINT64_MAX && keys[h] != k) h = (h + 1) & (cap - 1);
        keys[h] = k;
        vals[h] = e;
    }
    for (uint32_t e = 0; e < pn; e++) {
        uint32_t a = edge_vert(part, e, 0) + voff, b = edge_vert(part, e, 1) + voff;
        uint64_t k = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
        uint32_t h = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (cap - 1);
        while (keys[h] != UINT64_MAX && keys[h] != k) h = (h + 1) & (cap - 1);
        map[e] = keys[h] == k ? vals[h] : UINT32_MAX;
    }
    free(keys), free(vals);
    return map;
}

typedef uint32_t JoinOffsets[GEO_DOMAIN_COUNT];

Geometry* geometry_join(Geometry* const* parts, int n) {
    int nonempty = 0, last = -1;
    for (int p = 0; p < n; p++)
        if (parts[p] && !geometry_is_empty(parts[p])) nonempty++, last = p;
    if (nonempty == 0) return geometry_new();
    if (nonempty == 1) return geometry_ref(parts[last]); // nothing to join: the part itself, shared
    Geometry* g = geometry_new();
    if (!g) return NULL;
    JoinOffsets* off = calloc((size_t)n, sizeof *off);
    uint32_t** emap = calloc((size_t)n, sizeof *emap);
    bool ok = off && emap;
    // mesh
    int meshes = 0;
    const Mesh* like = NULL;
    for (int p = 0; p < n; p++)
        if (parts[p] && parts[p]->mesh) {
            meshes++;
            if (!like) like = parts[p]->mesh;
        }
    if (ok && meshes) {
        MeshBuild b;
        mb_init(&b, like, false, 0, 0, 0);
        for (int p = 0; p < n && !b.failed; p++) {
            const Mesh* m = parts[p] ? parts[p]->mesh : NULL;
            if (!m) continue;
            uint32_t v0 = b.nv;
            off[p][GEO_DOMAIN_POINT] = v0, off[p][GEO_DOMAIN_FACE] = b.nf, off[p][GEO_DOMAIN_CORNER] = b.nl;
            for (uint32_t v = 0; v < m->vert_count; v++) mb_vert(&b, m->co[v]);
            uint32_t tmp[64];
            for (uint32_t f = 0; f < m->face_count; f++) {
                uint32_t s = m->face_start[f], k = m->face_size[f];
                uint32_t* vv = k <= 64 ? tmp : malloc(sizeof *vv * k);
                if (!vv) {
                    b.failed = true;
                    break;
                }
                for (uint32_t i = 0; i < k; i++) vv[i] = v0 + m->loops[s + i];
                mb_face(&b, vv, m->uv ? (const float (*)[2])(m->uv + s) : NULL, k, m->face_mat ? m->face_mat[f] : 0, m->fflag ? m->fflag[f] : 0);
                if (vv != tmp) free(vv);
            }
            for (uint32_t e = 0; e < m->loose_count; e++) mb_loose(&b, v0 + m->loose[e][0], v0 + m->loose[e][1]);
        }
        Mesh* jm = calloc(1, sizeof *jm);
        if (jm && mb_finish(&b, jm)) { // mb_finish frees the builder either way
            g->mesh = jm;
        } else {
            if (!jm) mb_free(&b);
            free(jm);
            ok = false;
        }
        for (int p = 0; ok && p < n; p++)
            if (parts[p] && parts[p]->mesh) ok = (emap[p] = map_edges(g->mesh, parts[p]->mesh, off[p][GEO_DOMAIN_POINT])) != NULL;
        if (ok) ok = join_fill_attrs(g, parts, n, GEO_COMP_MESH, (const uint32_t (*)[GEO_DOMAIN_COUNT])off, emap);
    }
    // curves
    uint32_t nc = 0, np = 0;
    for (int p = 0; p < n; p++)
        if (parts[p] && parts[p]->curves) nc += parts[p]->curves->curve_count, np += parts[p]->curves->point_count;
    if (ok && (nc || np)) {
        GeoCurves* c = geometry_curves_ensure(g);
        ok = c && geo_curves_resize(c, nc, np);
        uint32_t ac = 0, ap = 0;
        for (int p = 0; ok && p < n; p++) {
            const GeoCurves* s = parts[p] ? parts[p]->curves : NULL;
            if (!s) continue;
            off[p][GEO_DOMAIN_POINT] = ap, off[p][GEO_DOMAIN_CURVE] = ac;
            for (uint32_t k = 0; k < s->curve_count; k++) c->offsets[ac + k] = ap + s->offsets[k], c->cyclic[ac + k] = s->cyclic[k];
            if (s->point_count) memcpy(c->co + ap, s->co, sizeof *c->co * s->point_count);
            ac += s->curve_count, ap += s->point_count;
        }
        if (ok) c->offsets[nc] = np;
        if (ok) ok = join_fill_attrs(g, parts, n, GEO_COMP_CURVES, (const uint32_t (*)[GEO_DOMAIN_COUNT])off, NULL);
    }
    // points
    uint32_t npt = 0;
    for (int p = 0; p < n; p++)
        if (parts[p] && parts[p]->points) npt += parts[p]->points->count;
    if (ok && npt) {
        GeoPoints* pts = geometry_points_ensure(g);
        ok = pts && geo_points_resize(pts, npt);
        uint32_t at = 0;
        for (int p = 0; ok && p < n; p++) {
            const GeoPoints* s = parts[p] ? parts[p]->points : NULL;
            if (!s) continue;
            off[p][GEO_DOMAIN_POINT] = at;
            if (s->count) memcpy(pts->co + at, s->co, sizeof *pts->co * s->count);
            at += s->count;
        }
        if (ok) ok = join_fill_attrs(g, parts, n, GEO_COMP_POINTS, (const uint32_t (*)[GEO_DOMAIN_COUNT])off, NULL);
    }
    // instances
    uint32_t ni = 0;
    for (int p = 0; p < n; p++)
        if (parts[p] && parts[p]->inst) ni += parts[p]->inst->count;
    if (ok && ni) {
        GeoInstances* in = geometry_instances_ensure(g);
        ok = in != NULL;
        uint32_t at = 0;
        for (int p = 0; ok && p < n; p++) {
            const GeoInstances* s = parts[p] ? parts[p]->inst : NULL;
            if (!s) continue;
            off[p][GEO_DOMAIN_INSTANCE] = at;
            for (uint32_t i = 0; ok && i < s->count; i++) {
                int r = s->ref[i] >= 0 && s->ref[i] < s->ref_count ? geo_instances_add_ref(in, s->refs[s->ref[i]]) : -1;
                ok = r >= 0 && geo_instances_add(in, r, s->xform[i]);
            }
            at += s->count;
        }
        if (ok) ok = join_fill_attrs(g, parts, n, GEO_COMP_INSTANCES, (const uint32_t (*)[GEO_DOMAIN_COUNT])off, NULL);
    }
    // volume
    for (int p = 0; ok && p < n; p++) {
        const GeoVolume* s = parts[p] ? parts[p]->volume : NULL;
        if (!s || !s->grid_count) continue;
        GeoVolume* v = geometry_volume_ensure(g);
        ok = v != NULL;
        for (int i = 0; ok && i < s->grid_count; i++) {
            const GeoGrid* gr = &s->grids[i];
            ok = geo_volume_add_grid(v, gr->name, gr->res, gr->bmin, gr->bmax);
            if (ok) memcpy(v->grids[v->grid_count - 1].data, gr->data, sizeof(float) * (size_t)gr->res[0] * gr->res[1] * gr->res[2]);
        }
    }
    for (int p = 0; emap && p < n; p++) free(emap[p]);
    free(emap);
    free(off);
    if (!ok) {
        geometry_unref(g);
        return NULL;
    }
    return g;
}

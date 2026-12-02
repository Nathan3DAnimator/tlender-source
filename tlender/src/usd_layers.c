// USD stages edited in layers (usd_layers.h, plan item P6): the link kept by the import, the edits found against it
// and the layer that says them.
#include "usd_layers.h"

#include <ctype.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "i18n.h"
#include "io_usd.h"
#include "io_usd_internal.h"
#include "material.h"
#include "platform.h"
#include "scene.h"

// --- Link -----------------------------------------------------------------------------------------------------------

void usd_link_free(UsdLink* l) {
    if (!l) return;
    free(l->objs);
    free(l->mats);
    free(l);
}

UsdLink* usd_link_copy(const UsdLink* l) {
    if (!l) return NULL;
    UsdLink* c = malloc(sizeof *c);
    if (!c) return NULL;
    *c = *l;
    c->objs = l->nobj ? malloc(sizeof *c->objs * (size_t)l->nobj) : NULL;
    c->mats = l->nmat ? malloc(sizeof *c->mats * (size_t)l->nmat) : NULL;
    if ((l->nobj && !c->objs) || (l->nmat && !c->mats)) {
        free(c->objs);
        free(c->mats);
        free(c);
        return NULL;
    }
    if (l->nobj) memcpy(c->objs, l->objs, sizeof *c->objs * (size_t)l->nobj);
    if (l->nmat) memcpy(c->mats, l->mats, sizeof *c->mats * (size_t)l->nmat);
    c->objcap = l->nobj;
    c->matcap = l->nmat;
    return c;
}

UsdLinkObj* usd_link_add_obj(UsdLink* l) {
    if (l->nobj >= l->objcap) {
        int cap = l->objcap ? l->objcap * 2 : 32;
        UsdLinkObj* n = realloc(l->objs, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        l->objs = n;
        l->objcap = cap;
    }
    UsdLinkObj* o = &l->objs[l->nobj++];
    memset(o, 0, sizeof *o);
    return o;
}

UsdLinkMat* usd_link_add_mat(UsdLink* l) {
    if (l->nmat >= l->matcap) {
        int cap = l->matcap ? l->matcap * 2 : 16;
        UsdLinkMat* n = realloc(l->mats, sizeof *n * (size_t)cap);
        if (!n) return NULL;
        l->mats = n;
        l->matcap = cap;
    }
    UsdLinkMat* m = &l->mats[l->nmat++];
    memset(m, 0, sizeof *m);
    return m;
}

void usd_link_mat_values(const Material* m, float v[USD_LINK_MAT_VALUES]) {
    IoPbr p;
    io_pbr_from_material(m, &p);
    v[0] = p.base_color[0], v[1] = p.base_color[1], v[2] = p.base_color[2];
    v[3] = p.metallic, v[4] = p.roughness, v[5] = p.ior, v[6] = p.alpha;
    v[7] = p.emission_color[0] * p.emission_strength;
    v[8] = p.emission_color[1] * p.emission_strength;
    v[9] = p.emission_color[2] * p.emission_strength;
    v[10] = p.coat, v[11] = p.coat_roughness;
}

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].name[0] == name[0] && strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int find_material(const Scene* s, const char* name) {
    for (int i = 0; i < s->material_count; i++)
        if (strcmp(s->materials[i].name, name) == 0) return i;
    return -1;
}

static const char* slot0_material(const Scene* s, const Object* o) {
    int mi = o->slot_count > 0 ? o->mat_slots[0] : -1;
    return mi >= 0 && mi < s->material_count ? s->materials[mi].name : "";
}

void usd_link_snapshot(UsdLink* l, const Scene* s) {
    int w = 0;
    for (int i = 0; i < l->nobj; i++) {
        UsdLinkObj* e = &l->objs[i];
        int oi = find_object(s, e->name);
        if (oi < 0) continue; // deleted: the layer deactivated it
        const Object* o = &s->objects[oi];
        mat4 m = e->world ? object_matrix(o) : object_local_matrix(o);
        memcpy(e->local, m.m, sizeof e->local);
        e->hidden = o->hide;
        snprintf(e->material, sizeof e->material, "%s", slot0_material(s, o));
        snprintf(e->parent, sizeof e->parent, "%s", o->parent >= 0 && o->parent < s->object_count ? s->objects[o->parent].name : "");
        e->multi_slot = o->slot_count > 1;
        l->objs[w++] = *e;
    }
    l->nobj = w;
    w = 0;
    for (int i = 0; i < l->nmat; i++) {
        UsdLinkMat* m = &l->mats[i];
        int mi = find_material(s, m->name);
        if (mi < 0) continue;
        usd_link_mat_values(&s->materials[mi], m->v);
        l->mats[w++] = *m;
    }
    l->nmat = w;
}

// --- .tlend ---------------------------------------------------------------------------------------------------------
// "usdlink <objects> <materials> <added>", "ulroot <path>", "ulxf <16>", per object "ulo <animated> <hidden> <multi>
// <world> <16>", "ulon <name>", "ulop <parent>", "ulox <xf>", "ulod <data>", "ulom <material>"; per material "ulm <kind> <12>",
// "ulmn <name>", "ulmp <prim>", "ulms <shader>".

static void put_floats(FILE* f, const float* v, int n) {
    for (int i = 0; i < n; i++) fprintf(f, " %.9g", (double)v[i]);
}

void usd_link_write(FILE* f, const UsdLink* l) {
    if (!l) return;
    fprintf(f, "usdlink %d %d %d\nulroot %s\nulxf", l->nobj, l->nmat, l->added, l->root);
    put_floats(f, l->root_xf, 16);
    fputc('\n', f);
    for (int i = 0; i < l->nobj; i++) {
        const UsdLinkObj* o = &l->objs[i];
        fprintf(f, "ulo %d %d %d %d", o->animated ? 1 : 0, o->hidden ? 1 : 0, o->multi_slot ? 1 : 0, o->world ? 1 : 0);
        put_floats(f, o->local, 16);
        fprintf(f, "\nulon %s\nulop %s\nulox %s\nulod %s\nulom %s\n", o->name, o->parent, o->xf, o->data, o->material);
    }
    for (int i = 0; i < l->nmat; i++) {
        const UsdLinkMat* m = &l->mats[i];
        fprintf(f, "ulm %d", m->shader_kind);
        put_floats(f, m->v, USD_LINK_MAT_VALUES);
        fprintf(f, "\nulmn %s\nulmp %s\nulms %s\n", m->name, m->prim, m->shader);
    }
}

static bool read_floats(const char* s, float* v, int n) {
    for (int i = 0; i < n; i++) {
        char* end;
        v[i] = strtof(s, &end);
        if (end == s) return false;
        s = end;
    }
    return true;
}

// The rest of a line after its tag ("ulon Cube.001" -> "Cube.001"); false when the tag differs.
static bool tagged(const char* line, const char* tag, char* out, size_t cap) {
    size_t n = strlen(tag);
    if (strncmp(line, tag, n) != 0 || (line[n] != ' ' && line[n] != '\0')) return false;
    snprintf(out, cap, "%s", line[n] ? line + n + 1 : "");
    return true;
}

UsdLink* usd_link_read(const char* first_line, UsdLinkNextLine next, void* user) {
    int no = 0, nm = 0, added = 0;
    if (sscanf(first_line, "usdlink %d %d %d", &no, &nm, &added) != 3 || no < 0 || nm < 0 || no > 10000000 || nm > 1000000)
        return NULL;
    UsdLink* l = calloc(1, sizeof *l);
    char* line = malloc(4096);
    if (!l || !line) {
        free(l);
        free(line);
        return NULL;
    }
    l->added = added;
    bool ok = next(user, line, 4096) && tagged(line, "ulroot", l->root, sizeof l->root) && next(user, line, 4096) &&
              strncmp(line, "ulxf", 4) == 0 && read_floats(line + 4, l->root_xf, 16);
    for (int i = 0; ok && i < no; i++) {
        UsdLinkObj* o = usd_link_add_obj(l);
        int an = 0, hi = 0, mu = 0, wo = 0, k = 0;
        ok = o && next(user, line, 4096) && sscanf(line, "ulo %d %d %d %d%n", &an, &hi, &mu, &wo, &k) == 4 && read_floats(line + k, o->local, 16);
        if (!ok) break;
        o->animated = an != 0, o->hidden = hi != 0, o->multi_slot = mu != 0, o->world = wo != 0;
        ok = next(user, line, 4096) && tagged(line, "ulon", o->name, sizeof o->name) && next(user, line, 4096) &&
             tagged(line, "ulop", o->parent, sizeof o->parent) && next(user, line, 4096) && tagged(line, "ulox", o->xf, sizeof o->xf) &&
             next(user, line, 4096) && tagged(line, "ulod", o->data, sizeof o->data) && next(user, line, 4096) &&
             tagged(line, "ulom", o->material, sizeof o->material);
    }
    for (int i = 0; ok && i < nm; i++) {
        UsdLinkMat* m = usd_link_add_mat(l);
        int kind = 0, k = 0;
        ok = m && next(user, line, 4096) && sscanf(line, "ulm %d%n", &kind, &k) == 1 && read_floats(line + k, m->v, USD_LINK_MAT_VALUES);
        if (!ok) break;
        m->shader_kind = kind;
        ok = next(user, line, 4096) && tagged(line, "ulmn", m->name, sizeof m->name) && next(user, line, 4096) &&
             tagged(line, "ulmp", m->prim, sizeof m->prim) && next(user, line, 4096) && tagged(line, "ulms", m->shader, sizeof m->shader);
    }
    free(line);
    if (!ok) {
        usd_link_free(l);
        return NULL;
    }
    return l;
}

// --- Edits ----------------------------------------------------------------------------------------------------------

static bool mat_differs(const float* a, const float* b, int n) {
    for (int i = 0; i < n; i++)
        if (fabsf(a[i] - b[i]) > 1e-5f * fmaxf(1.0f, fabsf(b[i]))) return true;
    return false;
}

static bool linked_mat(const UsdLink* l, const char* name) {
    for (int i = 0; i < l->nmat; i++)
        if (strcmp(l->mats[i].name, name) == 0) return true;
    return false;
}

static const UsdLinkMat* link_mat(const UsdLink* l, const char* name) {
    for (int i = 0; i < l->nmat; i++)
        if (strcmp(l->mats[i].name, name) == 0) return &l->mats[i];
    return NULL;
}

// Which objects of the scene the link has (out[i] true), counting the others as added.
static bool* linked_objects(const Scene* s, const UsdLink* l) {
    bool* in = calloc((size_t)s->object_count + 1, sizeof *in);
    if (!in) return NULL;
    for (int i = 0; i < l->nobj; i++) {
        int oi = find_object(s, l->objs[i].name);
        if (oi >= 0) in[oi] = true;
    }
    return in;
}

typedef enum { ED_NONE = 0, ED_MOVED = 1, ED_HIDDEN = 2, ED_SHOWN = 4, ED_DELETED = 8, ED_REBOUND = 16 } EditBits;

// What changed on a linked object (EditBits), with the reasons an edit can't be written counted.
static int object_edits(const Scene* s, const UsdLink* l, const UsdLinkObj* e, UsdEditCounts* c) {
    int oi = find_object(s, e->name);
    if (oi < 0) return ED_DELETED;
    const Object* o = &s->objects[oi];
    int bits = 0;
    const char* parent = o->parent >= 0 && o->parent < s->object_count ? s->objects[o->parent].name : "";
    mat4 m = e->world ? object_matrix(o) : object_local_matrix(o);
    bool moved = false;
    for (int k = 0; k < 16; k++)
        if (fabsf(m.m[k] - e->local[k]) > 1e-5f * fmaxf(1.0f, fabsf(e->local[k]))) moved = true;
    if (strcmp(parent, e->parent) != 0) {
        if (c) c->skipped_parent++;
    } else if (moved) {
        if (e->animated) {
            if (c) c->skipped_animated++;
        } else bits |= ED_MOVED;
    }
    if (o->hide && !e->hidden) bits |= ED_HIDDEN;
    if (!o->hide && e->hidden) bits |= ED_SHOWN;
    const char* mat = slot0_material(s, o);
    if (strcmp(mat, e->material) != 0) {
        if (e->multi_slot || o->slot_count > 1) {
            if (c) c->skipped_slots++;
        } else if (mat[0] && linked_mat(l, mat)) bits |= ED_REBOUND;
        else if (c) c->skipped_material++;
    }
    return bits;
}

void usd_link_count_edits(const Scene* s, UsdEditCounts* c) {
    memset(c, 0, sizeof *c);
    const UsdLink* l = s->usd_link;
    if (!l) return;
    for (int i = 0; i < l->nobj; i++) {
        int b = object_edits(s, l, &l->objs[i], c);
        c->moved += (b & ED_MOVED) != 0;
        c->hidden += (b & ED_HIDDEN) != 0;
        c->shown += (b & ED_SHOWN) != 0;
        c->deleted += (b & ED_DELETED) != 0;
        c->rebound += (b & ED_REBOUND) != 0;
    }
    for (int i = 0; i < l->nmat; i++) {
        int mi = find_material(s, l->mats[i].name);
        if (mi < 0) continue;
        float v[USD_LINK_MAT_VALUES];
        usd_link_mat_values(&s->materials[mi], v);
        if (!mat_differs(v, l->mats[i].v, USD_LINK_MAT_VALUES)) continue;
        if (l->mats[i].shader_kind == USD_SHADER_OTHER) c->skipped_material++;
        else c->materials++;
    }
    bool* in = linked_objects(s, l);
    for (int i = 0; in && i < s->object_count; i++) c->added += !in[i];
    free(in);
}

// --- The layer ------------------------------------------------------------------------------------------------------

// The prim at an absolute path in the layer: the existing spec or new `over`s down to it.
static UsdPrim* over_path(UsdArena* a, UsdLayer* L, const char* path) {
    UsdPrim* p = L->root;
    const char* c = path;
    while (*c == '/') c++;
    while (*c && p) {
        const char* e = c;
        while (*e && *e != '/') e++;
        char name[256];
        snprintf(name, sizeof name, "%.*s", (int)(e - c), c);
        UsdPrim* k = usd_child(p, name);
        if (!k) k = usd_new_prim(a, p, name, "", USD_SPEC_OVER);
        p = k;
        c = *e ? e + 1 : e;
    }
    return p;
}

static UsdProp* set_attr(UsdArena* a, UsdPrim* p, const char* name, const char* type, bool uniform) {
    UsdProp* pr = usd_add_prop(a, p, name);
    if (!pr) return NULL;
    pr->type_name = ua_strdup(a, type);
    pr->rel = false;
    pr->uniform = uniform;
    pr->nsamples = 0; // a default from here on (the samples the layer had for it are replaced)
    pr->has_targets = false;
    pr->ntargets = 0;
    return pr;
}

static void write_transform(UsdArena* a, UsdPrim* p, mat4 m) {
    double d[16];
    for (int k = 0; k < 16; k++) d[k] = m.m[k];
    UsdProp* t = set_attr(a, p, "xformOp:transform", "matrix4d", false);
    if (t) t->def = usd_v_double(a, UT_MATRIX4D, d);
    const char* ops[1] = { "xformOp:transform" };
    UsdProp* o = set_attr(a, p, "xformOpOrder", "token[]", true);
    if (o) o->def = usd_v_strs(a, UT_TOKEN, ops, 1);
}

static void write_binding(UsdArena* a, UsdPrim* p, const char* target) {
    UsdProp* r = usd_add_prop(a, p, "material:binding");
    if (!r) return;
    r->rel = true;
    r->type_name = NULL;
    r->ntargets = 0;
    r->has_targets = true;
    usd_add_target(a, r, target);
    if (!usd_has_api(p, "MaterialBindingAPI")) usd_add_api(a, p, "MaterialBindingAPI");
}

static void write_material_values(UsdArena* a, UsdLayer* L, const UsdLinkMat* m, const float* v) {
    UsdPrim* sh = over_path(a, L, m->shader);
    if (!sh) return;
    float c3[3];
    if (m->shader_kind == USD_SHADER_PREVIEW) {
        static const struct { const char* name; int at; } F[] = { { "inputs:metallic", 3 }, { "inputs:roughness", 4 },
                                                                  { "inputs:ior", 5 },      { "inputs:opacity", 6 },
                                                                  { "inputs:clearcoat", 10 }, { "inputs:clearcoatRoughness", 11 } };
        UsdProp* pr = set_attr(a, sh, "inputs:diffuseColor", "color3f", false);
        if (pr) pr->def = usd_v_float(a, UT_VEC3F, v);
        c3[0] = v[7], c3[1] = v[8], c3[2] = v[9];
        pr = set_attr(a, sh, "inputs:emissiveColor", "color3f", false);
        if (pr) pr->def = usd_v_float(a, UT_VEC3F, c3);
        for (size_t i = 0; i < sizeof F / sizeof F[0]; i++)
            if (fabsf(v[F[i].at] - m->v[F[i].at]) > 1e-6f) {
                pr = set_attr(a, sh, F[i].name, "float", false);
                if (pr) pr->def = usd_v_float(a, UT_FLOAT, &v[F[i].at]);
            }
        return;
    }
    // MaterialX Standard Surface (base written 1 so the color is the albedo; emission 1 with the color)
    bool ss = m->shader_kind == USD_SHADER_MTLX_SS;
    float one = 1.0f;
    UsdProp* pr = set_attr(a, sh, ss ? "inputs:base" : "inputs:base_weight", "float", false);
    if (pr) pr->def = usd_v_float(a, UT_FLOAT, &one);
    pr = set_attr(a, sh, "inputs:base_color", "color3f", false);
    if (pr) pr->def = usd_v_float(a, UT_VEC3F, v);
    struct { const char* ss; const char* pbr; int at; } F[] = {
        { "inputs:metalness", "inputs:base_metalness", 3 },     { "inputs:specular_roughness", "inputs:specular_roughness", 4 },
        { "inputs:specular_IOR", "inputs:specular_ior", 5 },    { "inputs:coat", "inputs:coat_weight", 10 },
        { "inputs:coat_roughness", "inputs:coat_roughness", 11 },
    };
    for (size_t i = 0; i < sizeof F / sizeof F[0]; i++)
        if (fabsf(v[F[i].at] - m->v[F[i].at]) > 1e-6f) {
            pr = set_attr(a, sh, ss ? F[i].ss : F[i].pbr, "float", false);
            if (pr) pr->def = usd_v_float(a, UT_FLOAT, &v[F[i].at]);
        }
    if (fabsf(v[6] - m->v[6]) > 1e-6f) {
        if (ss) {
            c3[0] = c3[1] = c3[2] = v[6];
            pr = set_attr(a, sh, "inputs:opacity", "color3f", false);
            if (pr) pr->def = usd_v_float(a, UT_VEC3F, c3);
        } else {
            pr = set_attr(a, sh, "inputs:geometry_opacity", "float", false);
            if (pr) pr->def = usd_v_float(a, UT_FLOAT, &v[6]);
        }
    }
    if (mat_differs(v + 7, m->v + 7, 3)) {
        float mx = fmaxf(v[7], fmaxf(v[8], v[9]));
        float e = mx > 0 ? mx : 0.0f;
        c3[0] = mx > 0 ? v[7] / mx : 1.0f, c3[1] = mx > 0 ? v[8] / mx : 1.0f, c3[2] = mx > 0 ? v[9] / mx : 1.0f;
        pr = set_attr(a, sh, ss ? "inputs:emission" : "inputs:emission_luminance", "float", false);
        if (pr) pr->def = usd_v_float(a, UT_FLOAT, &e);
        pr = set_attr(a, sh, "inputs:emission_color", "color3f", false);
        if (pr) pr->def = usd_v_float(a, UT_VEC3F, c3);
    }
}

static void path_dir(const char* path, char* out, size_t cap) { io_dirname(path, out, cap); }

static const char* base_name(const char* path) {
    const char* b = path;
    for (const char* c = path; *c; c++)
        if (*c == '/' || *c == '\\') b = c + 1;
    return b;
}

static bool same_path(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a == '\\' ? '/' : (char)tolower((unsigned char)*a);
        char y = *b == '\\' ? '/' : (char)tolower((unsigned char)*b);
        if (x != y) return false;
    }
    return *a == *b;
}

// How the layer at `from` names the file `to`: "./name" in the same folder, else the absolute path (forward slashes).
static void asset_path(const char* from, const char* to, char* out, size_t cap) {
    char d1[1024], d2[1024];
    path_dir(from, d1, sizeof d1);
    path_dir(to, d2, sizeof d2);
    if (same_path(d1, d2)) snprintf(out, cap, "./%s", base_name(to));
    else snprintf(out, cap, "%s", to);
    for (char* c = out; *c; c++)
        if (*c == '\\') *c = '/';
}

typedef struct AddedCtx {
    UsdLink* l;
    const Scene* s;
    const bool* linked; // the objects the link had (a new object under one of them is written in world space)
} AddedCtx;

static void on_added(void* user, int obj, const char* xf, const char* data) {
    AddedCtx* c = user;
    UsdLinkObj* e = usd_link_add_obj(c->l);
    if (!e) return;
    snprintf(e->name, sizeof e->name, "%s", c->s->objects[obj].name);
    snprintf(e->xf, sizeof e->xf, "%s", xf);
    snprintf(e->data, sizeof e->data, "%s", data && strcmp(data, xf) != 0 ? data : "");
    // the exporter wrote it under its root, in world space, when its parent was not new
    int p = c->s->objects[obj].parent;
    e->world = p >= 0 && p < c->s->object_count && c->linked[p];
}

static bool write_layer(const UsdLayer* L, const char* path, bool text) {
    char tmp[1100];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE* f = tl_fopen(tmp, "wb");
    if (!f) return false;
    bool ok;
    if (text) ok = usda_write(L, f);
    else {
        uint8_t* data = NULL;
        size_t len = 0;
        ok = usdc_write(L, &data, &len) && fwrite(data, 1, len, f) == len;
        free(data);
    }
    if (fclose(f) != 0) ok = false;
    if (!ok || !tl_replace_file(tmp, path)) {
        tl_remove_file(tmp);
        return false;
    }
    return true;
}

bool usd_layers_save(Scene* s, const char* path, const IoExportOptions* opt, IoReport* rep, char* err, size_t err_cap) {
    double t0 = tl_time_seconds();
    IoReport local;
    if (!rep) rep = &local;
    memset(rep, 0, sizeof *rep);
    UsdLink* l = s->usd_link;
    if (!l) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A cena não veio de um arquivo USD: importe um para editar em camadas."));
        return false;
    }
    int kind = opt ? opt->variant : 0;
    if (kind == 2) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("A camada de edições é .usda ou .usdc (um pacote .usdz não aceita camadas por cima)."));
        return false;
    }
    bool text = kind == 1;
    // The extension of the kind
    char out[1024];
    {
        const char* dot = strrchr(path, '.');
        const char* sl = base_name(path);
        size_t stem = dot && dot > sl ? (size_t)(dot - path) : strlen(path);
        snprintf(out, sizeof out, "%.*s.%s", (int)stem, path, text ? "usda" : "usdc");
    }
    UsdStage* st = calloc(1, sizeof *st);
    if (!st) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
        return false;
    }
    usd_stage_init(st);
    UsdArena* a = &st->arena;
    bool ok = false;
    UsdLayer* R = usd_load_layer_alone(st, l->root); // its own specs: what an edit layer merges into
    if (!R) R = usd_load_layer(st, l->root, NULL);   // a package: only its metadata are read
    if (!R) {
        if (err && err_cap) snprintf(err, err_cap, TR("Não foi possível ler o arquivo USD: %s"), st->err);
        goto done;
    }
    bool own = R->doc && strcmp(R->doc, USD_EDIT_LAYER_DOC) == 0;
    bool in_place = same_path(out, l->root);
    if (in_place && !own) {
        if (err && err_cap) snprintf(err, err_cap, "%s", TR("O arquivo de origem não é regravado: escolha outro nome para a camada de edições."));
        goto done;
    }
    if (in_place && R->crate == text) { // the kind of the existing edit layer wins over the variant
        text = !R->crate;
    }
    UsdLayer* L = R;
    if (!in_place) {
        L = usd_new_layer(st, out);
        if (!L) goto nomem;
        L->up_axis = R->up_axis;
        L->mpu = R->mpu, L->has_mpu = R->has_mpu;
        L->start = R->start, L->has_start = R->has_start;
        L->end = R->end, L->has_end = R->has_end;
        L->tcps = R->tcps, L->has_tcps = R->has_tcps;
        L->fps = R->fps, L->has_fps = R->has_fps;
        L->default_prim = R->default_prim;
        char rel[1024];
        asset_path(out, l->root, rel, sizeof rel);
        const char** subs = ua_alloc(a, sizeof(char*));
        if (!subs) goto nomem;
        subs[0] = ua_strdup(a, rel);
        L->sublayers = subs;
        L->nsub = 1;
    }
    L->doc = USD_EDIT_LAYER_DOC;
    mat4 root_xf, inv_root;
    memcpy(root_xf.m, l->root_xf, sizeof root_xf.m);
    if (!mat4_inverse(root_xf, &inv_root)) inv_root = mat4_identity();
    UsdEditCounts c;
    memset(&c, 0, sizeof c);
    for (int i = 0; i < l->nobj; i++) {
        const UsdLinkObj* e = &l->objs[i];
        int b = object_edits(s, l, e, &c);
        if (!b) continue;
        UsdPrim* p = over_path(a, L, e->xf);
        if (!p) goto nomem;
        if (b & ED_DELETED) {
            p->active = false;
            p->has_active = true;
            c.deleted++;
            continue;
        }
        const Object* o = &s->objects[find_object(s, e->name)];
        if (b & ED_MOVED) {
            mat4 m = e->world ? object_matrix(o) : object_local_matrix(o);
            if (!e->parent[0] || e->world) m = mat4_mul(inv_root, m); // the root prims carry the import's conversion
            write_transform(a, p, m);
            c.moved++;
        }
        if (b & (ED_HIDDEN | ED_SHOWN)) {
            UsdProp* pr = set_attr(a, p, "visibility", "token", false);
            if (pr) pr->def = usd_v_str(a, UT_TOKEN, (b & ED_HIDDEN) ? "invisible" : "inherited");
            if (b & ED_HIDDEN) c.hidden++;
            else c.shown++;
        }
        if (b & ED_REBOUND) {
            const UsdLinkMat* lm = link_mat(l, slot0_material(s, o));
            UsdPrim* d = e->data[0] ? over_path(a, L, e->data) : p;
            if (lm && d) write_binding(a, d, lm->prim);
            c.rebound++;
        }
    }
    for (int i = 0; i < l->nmat; i++) {
        int mi = find_material(s, l->mats[i].name);
        if (mi < 0) continue;
        float v[USD_LINK_MAT_VALUES];
        usd_link_mat_values(&s->materials[mi], v);
        if (!mat_differs(v, l->mats[i].v, USD_LINK_MAT_VALUES)) continue;
        if (l->mats[i].shader_kind == USD_SHADER_OTHER || !l->mats[i].shader[0]) {
            c.skipped_material++;
            continue;
        }
        write_material_values(a, L, &l->mats[i], v);
        c.materials++;
    }
    // New objects: a layer of their own (the exporter, in the stage's axes and units), the strongest sublayer
    bool* in = linked_objects(s, l);
    if (!in) goto nomem;
    int nadd = 0;
    for (int i = 0; i < s->object_count; i++) nadd += !in[i];
    int old_nobj = l->nobj;
    if (nadd) {
        char added[1100];
        const char* dot = strrchr(out, '.');
        snprintf(added, sizeof added, "%.*s_novos%d.%s", (int)(dot - out), out, l->added + 1, text ? "usda" : "usdc");
        bool* was = malloc(sizeof(bool) * (size_t)(s->object_count + 1));
        if (!was) {
            free(in);
            goto nomem;
        }
        for (int i = 0; i < s->object_count; i++) was[i] = s->objects[i].selected, s->objects[i].selected = !in[i];
        IoExportOptions eo;
        if (opt) eo = *opt;
        else io_format_defaults(&g_io_usd, NULL, &eo);
        eo.selected_only = true;
        eo.visible_only = false;
        eo.variant = text ? 1 : 0;
        eo.usd_edit_layer = false;
        eo.scale = 1.0f;
        AddedCtx ac = { l, s, in };
        char root_name[64];
        snprintf(root_name, sizeof root_name, "tlender_novos%d", l->added + 1);
        UsdExportHooks hk = { &inv_root, root_name, on_added, &ac };
        IoReport r2;
        char e2[256] = "";
        bool aok = usd_export_ex(s, added, &eo, &r2, e2, sizeof e2, &hk);
        for (int i = 0; i < s->object_count; i++) s->objects[i].selected = was[i];
        free(was);
        if (!aok) {
            free(in);
            l->nobj = old_nobj;
            if (err && err_cap) snprintf(err, err_cap, "%s", e2);
            goto done;
        }
        char rel[1024];
        asset_path(out, added, rel, sizeof rel);
        const char** subs = ua_alloc(a, sizeof(char*) * (size_t)(L->nsub + 1));
        if (!subs) {
            free(in);
            goto nomem;
        }
        subs[0] = ua_strdup(a, rel);
        for (int i = 0; i < L->nsub; i++) subs[i + 1] = L->sublayers[i];
        L->sublayers = subs;
        L->nsub++;
        l->added++;
        c.added = nadd;
    }
    free(in);
    if (!write_layer(L, out, text)) {
        l->nobj = old_nobj;
        if (err && err_cap) snprintf(err, err_cap, TR("Erro ao gravar %s"), out);
        goto done;
    }
    // The layer is the stage's root now; what was saved is the new baseline
    snprintf(l->root, sizeof l->root, "%s", out);
    usd_link_snapshot(l, s);
    rep->objects = c.moved + c.hidden + c.shown + c.deleted + c.rebound;
    rep->materials = c.materials;
    if (c.moved) io_report_warn(rep, TR("%d objetos movidos (xformOp:transform)"), c.moved);
    if (c.hidden || c.shown) io_report_warn(rep, TR("%d objetos ocultos e %d mostrados (visibility)"), c.hidden, c.shown);
    if (c.deleted) io_report_warn(rep, TR("%d objetos apagados (active = false)"), c.deleted);
    if (c.rebound) io_report_warn(rep, TR("%d objetos com outro material do estágio"), c.rebound);
    if (c.materials) io_report_warn(rep, TR("%d materiais editados"), c.materials);
    if (c.added) io_report_warn(rep, TR("%d objetos novos numa camada própria"), c.added);
    if (c.skipped_animated) io_report_warn(rep, TR("%d objetos com transformação animada não gravados"), c.skipped_animated);
    if (c.skipped_parent) io_report_warn(rep, TR("%d objetos com outro pai não gravados"), c.skipped_parent);
    if (c.skipped_slots) io_report_warn(rep, TR("%d objetos com vários slots de material: a troca não foi gravada"), c.skipped_slots);
    if (c.skipped_material) io_report_warn(rep, TR("%d materiais novos ou de outro shader não gravados na camada"), c.skipped_material);
    ok = true;
    goto done;
nomem:
    if (err && err_cap) snprintf(err, err_cap, "%s", TR("Memória insuficiente."));
done:
    usd_stage_free(st);
    free(st);
    rep->seconds = tl_time_seconds() - t0;
    return ok;
}

// Rig data: custom properties, drivers and object constraints of the scene (Scene.rig), their names and channels, the
// driver clipboard, and the upkeep when objects or bones are renamed, deleted or duplicated. The evaluation (the
// graph, the constraints' math, IK and Spline IK) is in rig_eval.c.
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "i18n.h"
#include "rig.h"
#include "animprop.h"
#include "pose_interp.h"
#include "scene.h"
#include "shapekey.h"
#include "rigphys.h"

static bool grow(void** arr, int* cap, int need, size_t elem) {
    if (need <= *cap) return true;
    int n = *cap ? *cap * 2 : 8;
    while (n < need) n *= 2;
    void* p = realloc(*arr, elem * (size_t)n);
    if (!p) return false;
    *arr = p;
    *cap = n;
    return true;
}

// ---------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------

void rig_data_free(RigData* r) {
    for (int i = 0; i < r->driver_count; i++) fcurve_free(&r->drivers[i].curve);
    free(r->props);
    free(r->pdata);
    free(r->drivers);
    free(r->ocons);
    pose_interps_free(r->interps, r->interp_count);
    memset(r, 0, sizeof *r);
}

bool rig_data_copy(RigData* dst, const RigData* src) {
    memset(dst, 0, sizeof *dst);
    dst->revision = src->revision;
    if (src->prop_count) {
        dst->props = malloc(sizeof *dst->props * (size_t)src->prop_count);
        if (!dst->props) goto fail;
        memcpy(dst->props, src->props, sizeof *dst->props * (size_t)src->prop_count);
        dst->prop_count = dst->prop_cap = src->prop_count;
    }
    if (src->pdata_len) {
        dst->pdata = malloc(src->pdata_len);
        if (!dst->pdata) goto fail;
        memcpy(dst->pdata, src->pdata, src->pdata_len);
        dst->pdata_len = dst->pdata_cap = src->pdata_len;
    }
    if (src->ocon_count) {
        dst->ocons = malloc(sizeof *dst->ocons * (size_t)src->ocon_count);
        if (!dst->ocons) goto fail;
        memcpy(dst->ocons, src->ocons, sizeof *dst->ocons * (size_t)src->ocon_count);
        dst->ocon_count = dst->ocon_cap = src->ocon_count;
    }
    if (src->driver_count) {
        dst->drivers = calloc((size_t)src->driver_count, sizeof *dst->drivers);
        if (!dst->drivers) goto fail;
        dst->driver_cap = src->driver_count;
        for (int i = 0; i < src->driver_count; i++) {
            dst->drivers[i] = src->drivers[i];
            if (!fcurve_copy(&dst->drivers[i].curve, &src->drivers[i].curve)) {
                dst->drivers[i].curve.keys = NULL;
                dst->driver_count = i;
                goto fail;
            }
            dst->driver_count = i + 1;
        }
    }
    if (!pose_interps_copy(&dst->interps, &dst->interp_count, src->interps, src->interp_count)) goto fail;
    dst->interp_cap = dst->interp_count;
    return true;
fail:
    rig_data_free(dst);
    return false;
}

void rig_touch(Scene* s) { s->rig.revision++; }

// ---------------------------------------------------------------------------
// Custom properties
// ---------------------------------------------------------------------------

static bool same_owner(int o1, const char* b1, int o2, const char* b2) {
    return o1 == o2 && strcmp(b1 ? b1 : "", b2 ? b2 : "") == 0;
}

bool rig_prop_name_reserved(const char* name) {
    if (!name || !name[0]) return true;
    if (strncmp(name, "con", 3) == 0 && isdigit((unsigned char)name[3])) return true; // constraint influences
    if (strncmp(name, "key_blocks[", 11) == 0 || strcmp(name, SHAPEKEY_EVAL_TIME_PATH) == 0) return true; // shape keys
    if (bone_tissue_prop_name(name)) return true; // Muscles & Fat values of bones (rigphys.h)
    for (const char* p = name; *p; p++)
        if (*p == '\n' || *p == '\r') return true;
    return false;
}

int rig_prop_find(const Scene* s, int object, const char* bone, const char* name) {
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (!p->group[0] && same_owner(p->object, p->bone, object, bone) && strcmp(p->name, name) == 0) return i;
    }
    return -1;
}

int rig_prop_find_in(const Scene* s, int object, const char* bone, const char* group, const char* name) {
    if (!group || !group[0]) return rig_prop_find(s, object, bone, name);
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (same_owner(p->object, p->bone, object, bone) && strcmp(p->group, group) == 0 && strcmp(p->name, name) == 0)
            return i;
    }
    return -1;
}

// Blender's path element of a name: ["name"] with " and \ escaped
static bool path_append_name(char* out, size_t cap, const char* name) {
    size_t n = strlen(out);
    if (n + 4 > cap) return false;
    out[n++] = '[';
    out[n++] = '"';
    for (const char* c = name; *c; c++) {
        if (*c == '"' || *c == '\\') {
            if (n + 1 >= cap) return false;
            out[n++] = '\\';
        }
        if (n + 1 >= cap) return false;
        out[n++] = *c;
    }
    if (n + 3 > cap) return false;
    out[n++] = '"';
    out[n++] = ']';
    out[n] = 0;
    return true;
}

bool rig_prop_path(const CustomProp* p, char* out, size_t cap) {
    if (strlen(p->group) >= cap) return false;
    snprintf(out, cap, "%s", p->group);
    return path_append_name(out, cap, p->name);
}

// The group path is the list's path and one [i]
static bool is_list_element(const char* group, const char* list, size_t ll) {
    if (strncmp(group, list, ll) != 0 || group[ll] != '[') return false;
    const char* c = group + ll + 1;
    if (!isdigit((unsigned char)*c)) return false;
    while (isdigit((unsigned char)*c)) c++;
    return c[0] == ']' && c[1] == 0;
}

int rig_prop_children(const Scene* s, int index, int* out, int cap) {
    if (index < 0 || index >= s->rig.prop_count) return 0;
    const CustomProp* g = &s->rig.props[index];
    if (g->type != PROP_GROUP && g->type != PROP_LIST) return 0;
    char path[TL_CURVE_PROP_LEN];
    if (!rig_prop_path(g, path, sizeof path)) return 0;
    size_t pl = strlen(path);
    int n = 0;
    for (int i = 0; i < s->rig.prop_count && n < cap; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (i == index || !same_owner(p->object, p->bone, g->object, g->bone)) continue;
        if (g->type == PROP_GROUP ? strcmp(p->group, path) == 0 : is_list_element(p->group, path, pl)) out[n++] = i;
    }
    return n;
}

int rig_prop_add_in(Scene* s, int object, const char* bone, const char* group, const char* name, int type) {
    if ((object < 0 && object != TL_OWNER_SCENE) || object >= s->object_count || !name || strlen(name) >= TL_CURVE_PROP_LEN ||
        (group && strlen(group) >= TL_CURVE_PROP_LEN))
        return -1;
    RigData* r = &s->rig;
    if (!grow((void**)&r->props, &r->prop_cap, r->prop_count + 1, sizeof *r->props)) return -1;
    CustomProp* p = &r->props[r->prop_count];
    memset(p, 0, sizeof *p);
    p->object = object;
    snprintf(p->bone, sizeof p->bone, "%s", bone ? bone : "");
    snprintf(p->group, sizeof p->group, "%s", group ? group : "");
    snprintf(p->name, sizeof p->name, "%s", name);
    p->type = type >= 0 && type < PROP_TYPE_COUNT ? type : PROP_FLOAT;
    p->min = -1e30f; // no limits: Blender's raw IDProperty (the importer sets the UI data's)
    p->max = 1e30f;
    p->soft_max = type == PROP_INT ? 10.0f : 1.0f;
    r->prop_count++;
    rig_touch(s);
    return r->prop_count - 1;
}

const uint8_t* rig_prop_data(const Scene* s, const CustomProp* p, uint32_t* len) {
    const RigData* r = &s->rig;
    if (!p->data_len || !r->pdata || (uint64_t)p->data_off + p->data_len >= r->pdata_len) {
        *len = 0;
        return NULL;
    }
    *len = p->data_len;
    return r->pdata + p->data_off;
}

bool rig_prop_set_data(Scene* s, int index, const void* data, uint32_t len) {
    RigData* r = &s->rig;
    if (index < 0 || index >= r->prop_count) return false;
    CustomProp* p = &r->props[index];
    if (!len || !data) {
        p->data_off = p->data_len = 0;
        return true;
    }
    uint32_t off = (r->pdata_len + 7u) & ~7u; // doubles stay aligned
    uint64_t need = (uint64_t)off + len + 1;
    if (need > 0x7fffffffu) return false;
    if (need > r->pdata_cap) {
        uint64_t cap = r->pdata_cap ? r->pdata_cap : 4096;
        while (cap < need) cap *= 2;
        uint8_t* d = realloc(r->pdata, (size_t)cap);
        if (!d) return false;
        r->pdata = d;
        r->pdata_cap = (uint32_t)cap;
    }
    memset(r->pdata + r->pdata_len, 0, off - r->pdata_len);
    memcpy(r->pdata + off, data, len);
    r->pdata[off + len] = 0;
    r->pdata_len = (uint32_t)need;
    p->data_off = off;
    p->data_len = len;
    return true;
}

bool rig_prop_set_text(Scene* s, int index, const char* text) {
    return rig_prop_set_data(s, index, text, text ? (uint32_t)strlen(text) : 0);
}

bool rig_prop_set_array(Scene* s, int index, const double* v, int n) {
    return rig_prop_set_data(s, index, v, n > 0 ? (uint32_t)(sizeof(double) * (size_t)n) : 0);
}

uint32_t rig_pdata_append(RigData* dst, const RigData* src) {
    if (!src->pdata_len) return 0;
    uint32_t off = (dst->pdata_len + 7u) & ~7u;
    uint64_t need = (uint64_t)off + src->pdata_len;
    if (need > 0x7fffffffu) return UINT32_MAX;
    if (need > dst->pdata_cap) {
        uint8_t* d = realloc(dst->pdata, (size_t)need);
        if (!d) return UINT32_MAX;
        dst->pdata = d;
        dst->pdata_cap = (uint32_t)need;
    }
    memset(dst->pdata + dst->pdata_len, 0, off - dst->pdata_len);
    memcpy(dst->pdata + off, src->pdata, src->pdata_len);
    dst->pdata_len = (uint32_t)need;
    return off;
}

// "prop" when free, else "prop.001", "prop.002"...
static void unique_prop_name(const Scene* s, int object, const char* bone, const char* base, int except, char* out) {
    char stem[TL_CURVE_PROP_LEN];
    snprintf(stem, sizeof stem, "%.40s", base && base[0] ? base : "prop");
    snprintf(out, TL_CURVE_PROP_LEN, "%s", stem);
    for (int n = 1; n < 1000; n++) {
        int f = rig_prop_find(s, object, bone, out);
        if (f < 0 || f == except) return;
        snprintf(out, TL_CURVE_PROP_LEN, "%s.%03d", stem, n);
    }
}

int rig_prop_add(Scene* s, int object, const char* bone, const char* name, int type) {
    if (object < 0 || object >= s->object_count || (name && name[0] && rig_prop_name_reserved(name))) return -1;
    RigData* r = &s->rig;
    if (!grow((void**)&r->props, &r->prop_cap, r->prop_count + 1, sizeof *r->props)) return -1;
    CustomProp* p = &r->props[r->prop_count];
    memset(p, 0, sizeof *p);
    p->object = object;
    snprintf(p->bone, sizeof p->bone, "%s", bone ? bone : "");
    unique_prop_name(s, object, bone, name, -1, p->name);
    p->type = type >= 0 && type < PROP_TYPE_COUNT ? type : PROP_FLOAT;
    // Blender's defaults: 1.0 in 0..1 (soft) with wide hard limits; int 1; bool on.
    p->value = p->def = 1.0f;
    p->min = type == PROP_BOOL ? 0.0f : -10000.0f;
    p->max = type == PROP_BOOL ? 1.0f : 10000.0f;
    p->soft_min = 0.0f;
    p->soft_max = type == PROP_INT ? 10.0f : 1.0f;
    r->prop_count++;
    rig_touch(s);
    return r->prop_count - 1;
}

void rig_prop_remove(Scene* s, int index) {
    RigData* r = &s->rig;
    if (index < 0 || index >= r->prop_count) return;
    const CustomProp* g = &r->props[index];
    char path[TL_CURVE_PROP_LEN] = "";
    bool sub = (g->type == PROP_GROUP || g->type == PROP_LIST) && rig_prop_path(g, path, sizeof path);
    int object = g->object;
    char bone[TL_BONE_NAME_LEN];
    snprintf(bone, sizeof bone, "%s", g->bone);
    size_t pl = strlen(path);
    int w = 0;
    for (int i = 0; i < r->prop_count; i++) { // a group or list goes with what is inside it
        const CustomProp* p = &r->props[i];
        bool inside = sub && same_owner(p->object, p->bone, object, bone) && strncmp(p->group, path, pl) == 0;
        if (i == index || inside) continue;
        if (w != i) r->props[w] = r->props[i];
        w++;
    }
    r->prop_count = w;
    rig_touch(s);
}

float rig_prop_clamp(const CustomProp* p, float v) {
    if (!prop_type_is_number(p->type)) return 0.0f;
    if (v != v) v = p->def;
    if (p->type == PROP_BOOL) return v >= 0.5f ? 1.0f : 0.0f;
    if (p->type == PROP_INT) v = floorf(v + 0.5f);
    float lo = p->min, hi = p->max > p->min ? p->max : p->min;
    return v < lo ? lo : v > hi ? hi : v;
}

int rig_props_of(const Scene* s, int object, const char* bone, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->rig.prop_count && n < cap; i++)
        if (!s->rig.props[i].group[0] && same_owner(s->rig.props[i].object, s->rig.props[i].bone, object, bone))
            out[n++] = i;
    return n;
}

// The curves, drivers and driver variables that address (object, bone, CH_PROP, from) now use `to`.
static void rename_prop_refs(Scene* s, int object, const char* bone, const char* from, const char* to) {
    if (object >= 0 && object < s->object_count) {
        const Object* o = &s->objects[object];
        for (int l = 0; l < s->layer_count; l++) {
            Action* act = scene_action(s, o->layer_action[l]);
            if (!act) continue;
            for (int c = 0; c < act->curve_count; c++) {
                FCurve* cu = &act->curves[c];
                if (cu->channel == CH_PROP && strcmp(cu->bone, bone) == 0 && strcmp(cu->prop, from) == 0) {
                    snprintf(cu->prop, sizeof cu->prop, "%s", to);
                    action_touch(act);
                }
            }
        }
    }
    for (int d = 0; d < s->rig.driver_count; d++) {
        Driver* dr = &s->rig.drivers[d];
        if (dr->channel == CH_PROP && same_owner(dr->object, dr->bone, object, bone) && strcmp(dr->prop, from) == 0)
            snprintf(dr->prop, sizeof dr->prop, "%s", to);
        for (int v = 0; v < dr->var_count; v++)
            for (int t = 0; t < 2; t++) {
                DriverTarget* tg = &dr->vars[v].t[t];
                if (tg->channel == CH_PROP && same_owner(tg->object, tg->bone, object, bone) && strcmp(tg->prop, from) == 0)
                    snprintf(tg->prop, sizeof tg->prop, "%s", to);
            }
    }
}


void rig_shapekey_renamed(Scene* s, int mesh, const char* old_name, const char* new_name) {
    char from[TL_CURVE_PROP_LEN], to[TL_CURVE_PROP_LEN];
    shapekey_value_path(old_name, from, sizeof from);
    shapekey_value_path(new_name, to, sizeof to);
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_MESH && s->objects[i].mesh == mesh) rename_prop_refs(s, i, "", from, to);
    for (int i = 0; i < s->rig.interp_count; i++) { // I22: the keys the Pose Interpolators drive
        PoseInterp* pi = &s->rig.interps[i];
        if (pi->object < 0 || pi->object >= s->object_count || s->objects[pi->object].mesh != mesh) continue;
        for (int p = 0; p < pi->pose_count; p++)
            if (strcmp(pi->poses[p].key, old_name) == 0) snprintf(pi->poses[p].key, sizeof pi->poses[p].key, "%s", new_name);
    }
    rig_touch(s);
}

bool rig_channel_range(const Scene* s, int object, const char* bone, const char* prop, float* lo, float* hi) {
    if (object < 0 || object >= s->object_count || (bone && bone[0]) || !prop) return false;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_MESH || o->mesh < 0 || o->mesh >= s->mesh_cap || !s->meshes[o->mesh].sk) return false;
    const Mesh* m = &s->meshes[o->mesh];
    if (strcmp(prop, SHAPEKEY_EVAL_TIME_PATH) == 0) {
        *lo = 0.0f;
        *hi = 1048574.0f; // Blender's MAXFRAME
        return true;
    }
    char name[TL_SHAPEKEY_NAME_LEN];
    int k = shapekey_parse_value_path(prop, name, sizeof name) ? shapekey_find(m, name) : -1;
    if (k < 0) return false;
    *lo = m->sk->keys[k].slider_min;
    *hi = m->sk->keys[k].slider_max;
    return true;
}

bool rig_prop_rename(Scene* s, int index, const char* name) {
    if (index < 0 || index >= s->rig.prop_count || rig_prop_name_reserved(name)) return false;
    CustomProp* p = &s->rig.props[index];
    if (strcmp(p->name, name) == 0) return true;
    if (rig_prop_find(s, p->object, p->bone, name) >= 0) return false;
    char old[TL_CURVE_PROP_LEN];
    snprintf(old, sizeof old, "%s", p->name);
    char from[TL_CURVE_PROP_LEN] = "", to[TL_CURVE_PROP_LEN];
    bool sub = (p->type == PROP_GROUP || p->type == PROP_LIST) && rig_prop_path(p, from, sizeof from);
    snprintf(p->name, sizeof p->name, "%.47s", name);
    if (sub && rig_prop_path(p, to, sizeof to)) { // the properties inside move with it
        size_t fl = strlen(from);
        for (int i = 0; i < s->rig.prop_count; i++) {
            CustomProp* c = &s->rig.props[i];
            if (!same_owner(c->object, c->bone, p->object, p->bone) || strncmp(c->group, from, fl) != 0) continue;
            char g[TL_CURVE_PROP_LEN * 2];
            snprintf(g, sizeof g, "%s%s", to, c->group + fl);
            if (strlen(g) < sizeof c->group) snprintf(c->group, sizeof c->group, "%s", g);
        }
    }
    rename_prop_refs(s, p->object, p->bone, old, p->name);
    rig_touch(s);
    return true;
}

// ---------------------------------------------------------------------------
// Drivers
// ---------------------------------------------------------------------------

int rig_driver_find(const Scene* s, int object, const char* bone, int channel, const char* prop) {
    for (int i = 0; i < s->rig.driver_count; i++) {
        const Driver* d = &s->rig.drivers[i];
        if (d->channel == channel && same_owner(d->object, d->bone, object, bone) &&
            (channel != CH_PROP || strcmp(d->prop, prop ? prop : "") == 0))
            return i;
    }
    return -1;
}

static void var_defaults(DriverVar* v, int type, int object) {
    memset(v, 0, sizeof *v);
    if (type == DVAR_CONTEXT) object = TL_OWNER_SCENE; // a property of the scene
    else if (object == TL_OWNER_SCENE && type != DVAR_SINGLE_PROP) object = -1; // transforms need an object
    v->type = type;
    for (int t = 0; t < 2; t++) {
        v->t[t].object = object;
        v->t[t].channel = CH_LOC_X;
        v->t[t].transform = DT_LOC_X;
        v->t[t].space = DSPACE_WORLD;
    }
    if (type == DVAR_SINGLE_PROP || type == DVAR_CONTEXT) v->t[0].channel = CH_PROP;
    if (type == DVAR_TRANSFORM) v->t[0].space = DSPACE_WORLD;
}

static void unique_var_name(const Driver* d, int except, char* out) {
    snprintf(out, TL_DRIVER_VAR_LEN, "var");
    for (int n = 1; n < 100; n++) {
        bool taken = false;
        for (int v = 0; v < d->var_count && !taken; v++) taken = v != except && strcmp(d->vars[v].name, out) == 0;
        if (!taken) return;
        snprintf(out, TL_DRIVER_VAR_LEN, "var_%03d", n);
    }
}

int rig_driver_add(Scene* s, int object, const char* bone, int channel, const char* prop) {
    bool scene_prop = object == TL_OWNER_SCENE && channel == CH_PROP && !(bone && bone[0]); // animprop.h
    if ((!scene_prop && (object < 0 || object >= s->object_count)) || channel < 0 || channel >= CH_COUNT) return -1;
    int found = rig_driver_find(s, object, bone, channel, prop);
    if (found >= 0) return found;
    RigData* r = &s->rig;
    if (!grow((void**)&r->drivers, &r->driver_cap, r->driver_count + 1, sizeof *r->drivers)) return -1;
    Driver* d = &r->drivers[r->driver_count];
    memset(d, 0, sizeof *d);
    d->object = object;
    snprintf(d->bone, sizeof d->bone, "%s", bone ? bone : "");
    d->channel = channel;
    snprintf(d->prop, sizeof d->prop, "%s", channel == CH_PROP && prop ? prop : "");
    d->type = DRIVER_SUM; // the variable's value as is (Blender's default is Scripted "var")
    snprintf(d->expr, sizeof d->expr, "var");
    d->enabled = true;
    fcurve_init(&d->curve, "", CH_LOC_X, NULL);
    var_defaults(&d->vars[0], DVAR_SINGLE_PROP, object);
    snprintf(d->vars[0].name, sizeof d->vars[0].name, "var");
    d->var_count = 1;
    r->driver_count++;
    rig_touch(s);
    return r->driver_count - 1;
}

void rig_driver_remove(Scene* s, int index) {
    RigData* r = &s->rig;
    if (index < 0 || index >= r->driver_count) return;
    fcurve_free(&r->drivers[index].curve);
    memmove(&r->drivers[index], &r->drivers[index + 1], sizeof *r->drivers * (size_t)(r->driver_count - index - 1));
    r->driver_count--;
    rig_touch(s);
}

int rig_driver_var_add(Scene* s, int driver, int type) {
    if (driver < 0 || driver >= s->rig.driver_count) return -1;
    Driver* d = &s->rig.drivers[driver];
    if (d->var_count >= TL_DRIVER_VARS) return -1;
    DriverVar* v = &d->vars[d->var_count];
    var_defaults(v, type, d->object);
    unique_var_name(d, -1, v->name);
    d->var_count++;
    rig_touch(s);
    return d->var_count - 1;
}

void rig_driver_var_remove(Scene* s, int driver, int var) {
    if (driver < 0 || driver >= s->rig.driver_count) return;
    Driver* d = &s->rig.drivers[driver];
    if (var < 0 || var >= d->var_count) return;
    memmove(&d->vars[var], &d->vars[var + 1], sizeof d->vars[0] * (size_t)(d->var_count - var - 1));
    d->var_count--;
    rig_touch(s);
}

// --- Channels ---

static Armature* owner_armature(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return NULL;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_ARMATURE || o->armature < 0 || o->armature >= s->armature_cap || !s->armatures[o->armature].used)
        return NULL;
    return &s->armatures[o->armature];
}

// "con3" -> 3, "con3.w1" -> 3 and *w = 1; -1 when it isn't a constraint path.
static int parse_con_path(const char* prop, int* w) {
    *w = -1;
    if (!prop || strncmp(prop, "con", 3) != 0 || !isdigit((unsigned char)prop[3])) return -1;
    char* end = NULL;
    long k = strtol(prop + 3, &end, 10);
    if (strcmp(end, ".pole") == 0) { // an IK's pole angle (-2)
        *w = -2;
    } else if (*end == '.' && end[1] == 'w' && isdigit((unsigned char)end[2])) {
        char* e2 = NULL;
        *w = (int)strtol(end + 2, &e2, 10);
        if (*e2) return -1;
    } else if (*end) {
        return -1;
    }
    return (int)k;
}

float* rig_channel_ptr(Scene* s, int object, const char* bone, int channel, const char* prop) {
    if (object < 0 || object >= s->object_count || channel < 0 || channel >= CH_COUNT) return NULL;
    Object* o = &s->objects[object];
    bool is_bone = bone && bone[0];
    if (channel == CH_PROP) {
        int w = -1, k = parse_con_path(prop, &w);
        if (k >= 0) {
            BoneConstraint* c = NULL;
            if (is_bone) {
                Armature* a = owner_armature(s, object);
                int b = a ? armature_find_bone(a, bone) : -1;
                if (b < 0 || k >= a->bones[b].con_count) return NULL;
                c = &a->bones[b].cons[k];
            } else {
                int idx[64];
                int n = rig_ocons_of(s, object, idx, 64);
                if (k >= n) return NULL;
                c = &s->rig.ocons[idx[k]].c;
            }
            if (w == -2) return c->type == CON_IK ? &c->pole_angle : NULL;
            if (w < 0) return &c->influence;
            return c->type == CON_ARMATURE && w < con_list_count(c) ? &c->list.weight[w] : NULL;
        }
        if (!is_bone && o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].sk && prop) {
            Mesh* m = &s->meshes[o->mesh];
            char name[TL_SHAPEKEY_NAME_LEN];
            if (strcmp(prop, SHAPEKEY_EVAL_TIME_PATH) == 0) return &m->sk->eval_time;
            if (shapekey_parse_value_path(prop, name, sizeof name)) {
                int k = shapekey_find(m, name);
                return k >= 0 ? &m->sk->keys[k].value : NULL;
            }
        }
        if (is_bone && bone_tissue_prop_name(prop)) { // a bone's Muscles & Fat values (rigphys.h)
            Armature* a = owner_armature(s, object);
            int b = a ? armature_find_bone(a, bone) : -1;
            return b >= 0 ? bone_tissue_prop(&a->bones[b], prop) : NULL;
        }
        if (!is_bone && o->type == OBJ_ARMATURE && prop && strcmp(prop, BONESIM_INFLUENCE_PROP) == 0) { // the simulation's layer
            Armature* a = owner_armature(s, object);
            return a ? &a->dyn.influence : NULL;
        }
        int p = rig_prop_find(s, object, is_bone ? bone : "", prop ? prop : "");
        return p >= 0 ? &s->rig.props[p].value : NULL;
    }
    if (is_bone) {
        Armature* a = owner_armature(s, object);
        int b = a ? armature_find_bone(a, bone) : -1;
        if (b < 0) return NULL;
        Bone* bn = &a->bones[b];
        if (channel <= CH_LOC_Z) return &bn->loc.x + channel;
        if (channel <= CH_ROT_Z) return &bn->quat[1 + channel - CH_ROT_X];
        if (channel <= CH_SCALE_Z) return &bn->scale.x + (channel - CH_SCALE_X);
        return &bn->quat[0]; // CH_ROT_W
    }
    if (channel <= CH_LOC_Z) return &o->loc.x + channel;
    if (channel <= CH_ROT_Z) return &o->rot.x + (channel - CH_ROT_X);
    if (channel <= CH_SCALE_Z) return &o->scale.x + (channel - CH_SCALE_X);
    return NULL; // objects keep Euler rotations: no W
}

void rig_channel_label(const Scene* s, int object, const char* bone, int channel, const char* prop, char* out, int cap) {
    // Any other animatable property (animprop.h: data, modifiers, materials, the scene) has its own name
    if (channel == CH_PROP && !(bone && bone[0]) && prop && (object == TL_OWNER_SCENE || rig_channel_ptr((Scene*)s, object, "", CH_PROP, prop) == NULL) &&
        animprop_label(s, object, prop, out, cap))
        return;
    const char* oname = object >= 0 && object < s->object_count ? s->objects[object].name : "?";
    static const char* names[CH_PROP] = { N_("Localização X"), N_("Localização Y"), N_("Localização Z"),
                                          N_("Rotação X"),     N_("Rotação Y"),     N_("Rotação Z"),
                                          N_("Escala X"),      N_("Escala Y"),      N_("Escala Z"),
                                          N_("Rotação W") };
    char what[96];
    if (channel >= 0 && channel < CH_PROP) {
        snprintf(what, sizeof what, "%s", TR(names[channel]));
    } else {
        int w = -1, k = parse_con_path(prop, &w);
        const BoneConstraint* c = NULL;
        if (k >= 0) {
            Scene* ms = (Scene*)s;
            float* ptr = rig_channel_ptr(ms, object, bone, CH_PROP, prop);
            (void)ptr;
            if (bone && bone[0]) {
                const Armature* a = owner_armature(ms, object);
                int b = a ? armature_find_bone(a, bone) : -1;
                if (b >= 0 && k < a->bones[b].con_count) c = &a->bones[b].cons[k];
            } else {
                int idx[64];
                int n = rig_ocons_of(s, object, idx, 64);
                if (k < n) c = &s->rig.ocons[idx[k]].c;
            }
        }
        char skn[TL_SHAPEKEY_NAME_LEN];
        if (!c && !(bone && bone[0]) && prop && shapekey_parse_value_path(prop, skn, sizeof skn)) {
            snprintf(what, sizeof what, TR("Shape key %s"), skn);
        } else if (!c && !(bone && bone[0]) && prop && strcmp(prop, SHAPEKEY_EVAL_TIME_PATH) == 0) {
            snprintf(what, sizeof what, "%s", TR("Tempo de avaliação"));
        } else if (c && w >= 0) {
            char tn[TL_BONE_NAME_LEN];
            con_list_get(c, w, tn);
            snprintf(what, sizeof what, "%s > %s %s", c->name, TR("Peso"), tn);
        } else if (c) {
            snprintf(what, sizeof what, "%s > %s", c->name, TR("Influência"));
        } else {
            snprintf(what, sizeof what, "%s", prop ? prop : "");
        }
    }
    if (bone && bone[0]) snprintf(out, (size_t)cap, "%s > %s > %s", oname, bone, what);
    else snprintf(out, (size_t)cap, "%s > %s", oname, what);
}

// --- Clipboard ---

static struct {
    bool ready;
    int object;
    char bone[TL_BONE_NAME_LEN];
    int channel;
    char prop[TL_CURVE_PROP_LEN];
} g_clip;

void rig_driver_copy_as_new(int object, const char* bone, int channel, const char* prop) {
    g_clip.ready = true;
    g_clip.object = object;
    snprintf(g_clip.bone, sizeof g_clip.bone, "%s", bone ? bone : "");
    g_clip.channel = channel;
    snprintf(g_clip.prop, sizeof g_clip.prop, "%s", prop ? prop : "");
}

bool rig_driver_clipboard_ready(void) { return g_clip.ready; }

int rig_driver_paste(Scene* s, int object, const char* bone, int channel, const char* prop) {
    if (!g_clip.ready || (g_clip.object != TL_OWNER_SCENE && (g_clip.object < 0 || g_clip.object >= s->object_count))) return -1;
    if (g_clip.object == object && g_clip.channel == channel && strcmp(g_clip.bone, bone ? bone : "") == 0 &&
        (channel != CH_PROP || strcmp(g_clip.prop, prop ? prop : "") == 0))
        return -1; // a channel driven by itself
    int d = rig_driver_add(s, object, bone, channel, prop);
    if (d < 0) return -1;
    Driver* dr = &s->rig.drivers[d];
    dr->type = DRIVER_SUM;
    DriverVar* v = &dr->vars[0];
    var_defaults(v, DVAR_SINGLE_PROP, g_clip.object);
    snprintf(v->name, sizeof v->name, "var");
    dr->var_count = 1;
    v->t[0].object = g_clip.object;
    snprintf(v->t[0].bone, sizeof v->t[0].bone, "%s", g_clip.bone);
    v->t[0].channel = g_clip.channel;
    snprintf(v->t[0].prop, sizeof v->t[0].prop, "%s", g_clip.prop);
    rig_touch(s);
    return d;
}

// ---------------------------------------------------------------------------
// Object constraints
// ---------------------------------------------------------------------------

bool constraint_allowed_on_object(int type) {
    return type > CON_NONE && type < CON_COUNT && type != CON_IK && type != CON_SPLINE_IK && type != CON_ARMATURE;
}

int rig_ocons_of(const Scene* s, int object, int* out, int cap) {
    int n = 0;
    for (int i = 0; i < s->rig.ocon_count; i++)
        if (s->rig.ocons[i].object == object) {
            if (n < cap) out[n] = i;
            n++;
        }
    return n < cap ? n : cap;
}

int rig_ocon_slot(const Scene* s, int index) {
    if (index < 0 || index >= s->rig.ocon_count) return -1;
    int obj = s->rig.ocons[index].object, n = 0;
    for (int i = 0; i < index; i++) n += s->rig.ocons[i].object == obj;
    return n;
}

int rig_ocon_add(Scene* s, int object, int type) {
    if (object < 0 || object >= s->object_count || !constraint_allowed_on_object(type)) return -1;
    RigData* r = &s->rig;
    int idx[TL_BONE_MAX_CONSTRAINTS + 1];
    if (rig_ocons_of(s, object, idx, TL_BONE_MAX_CONSTRAINTS + 1) >= TL_BONE_MAX_CONSTRAINTS) return -1;
    if (!grow((void**)&r->ocons, &r->ocon_cap, r->ocon_count + 1, sizeof *r->ocons)) return -1;
    // The defaults and the unique name come from the bone stack: a scratch bone holding the object's constraints.
    Bone tmp;
    memset(&tmp, 0, sizeof tmp);
    int n = rig_ocons_of(s, object, idx, TL_BONE_MAX_CONSTRAINTS);
    for (int i = 0; i < n; i++) tmp.cons[i] = r->ocons[idx[i]].c;
    tmp.con_count = n;
    int k = bone_constraint_add(&tmp, type);
    if (k < 0) return -1;
    BoneConstraint c = tmp.cons[k];
    if (type == CON_CHILD_OF || type == CON_ACTION) c.owner_space = CON_SPACE_WORLD; // objects have no pose space
    if (type == CON_ACTION) c.owner_space = CON_SPACE_LOCAL;
    // After the object's last constraint, so its stack stays contiguous; a first one goes before the later objects' (the
    // evaluation reads the array as one run per object, in the objects' order).
    int at = n ? idx[n - 1] + 1 : 0;
    while (!n && at < r->ocon_count && r->ocons[at].object < object) at++;
    memmove(&r->ocons[at + 1], &r->ocons[at], sizeof *r->ocons * (size_t)(r->ocon_count - at));
    r->ocons[at].object = object;
    r->ocons[at].c = c;
    r->ocon_count++;
    rig_touch(s);
    return at;
}

void rig_ocon_remove(Scene* s, int index) {
    RigData* r = &s->rig;
    if (index < 0 || index >= r->ocon_count) return;
    memmove(&r->ocons[index], &r->ocons[index + 1], sizeof *r->ocons * (size_t)(r->ocon_count - index - 1));
    r->ocon_count--;
    rig_touch(s);
}

void rig_ocon_move(Scene* s, int index, int dir) {
    RigData* r = &s->rig;
    if (index < 0 || index >= r->ocon_count) return;
    int obj = r->ocons[index].object, j = index + dir;
    while (j >= 0 && j < r->ocon_count && r->ocons[j].object != obj) j += dir;
    if (j < 0 || j >= r->ocon_count) return;
    ObjConstraint t = r->ocons[index];
    r->ocons[index] = r->ocons[j];
    r->ocons[j] = t;
    rig_touch(s);
}

// ---------------------------------------------------------------------------
// Upkeep
// ---------------------------------------------------------------------------

void rig_objects_removed(Scene* s, const int* remap, int old_count) {
    RigData* r = &s->rig;
#define MAP(i) ((i) == TL_OWNER_SCENE ? TL_OWNER_SCENE : ((i) >= 0 && (i) < old_count ? remap[(i)] : -1))
    int w = 0;
    for (int i = 0; i < r->prop_count; i++) {
        CustomProp p = r->props[i];
        p.object = MAP(p.object);
        if (p.object >= 0) r->props[w++] = p;
    }
    r->prop_count = w;
    w = 0;
    for (int i = 0; i < r->ocon_count; i++) {
        ObjConstraint c = r->ocons[i];
        c.object = MAP(c.object);
        if (c.object >= 0) r->ocons[w++] = c;
    }
    r->ocon_count = w;
    w = 0;
    for (int i = 0; i < r->driver_count; i++) {
        Driver* d = &r->drivers[i];
        int o = MAP(d->object);
        if (o < 0 && o != TL_OWNER_SCENE) {
            fcurve_free(&d->curve);
            continue;
        }
        d->object = o;
        for (int v = 0; v < d->var_count; v++)
            for (int t = 0; t < 2; t++) d->vars[v].t[t].object = MAP(d->vars[v].t[t].object);
        if (w != i) r->drivers[w] = *d;
        w++;
    }
    r->driver_count = w;
    w = 0;
    for (int i = 0; i < r->interp_count; i++) { // I22: the interpolators of removed meshes go with them
        PoseInterp pi = r->interps[i];
        pi.object = MAP(pi.object);
        if (pi.object < 0) {
            pose_interp_free_runtime(&pi);
            free(pi.poses);
            continue;
        }
        r->interps[w++] = pi;
    }
    r->interp_count = w;
#undef MAP
    rig_touch(s);
}

void rig_objects_duplicated(Scene* s, const int* copy_of, int count) {
    RigData* r = &s->rig;
    int np = r->prop_count, nd = r->driver_count, nc = r->ocon_count;
    for (int i = 0; i < np; i++) {
        int o = r->props[i].object;
        if (o < 0 || o >= count || copy_of[o] < 0) continue;
        if (!grow((void**)&r->props, &r->prop_cap, r->prop_count + 1, sizeof *r->props)) break;
        r->props[r->prop_count] = r->props[i];
        r->props[r->prop_count++].object = copy_of[o];
    }
    for (int i = 0; i < nc; i++) {
        int o = r->ocons[i].object;
        if (o < 0 || o >= count || copy_of[o] < 0) continue;
        if (!grow((void**)&r->ocons, &r->ocon_cap, r->ocon_count + 1, sizeof *r->ocons)) break;
        r->ocons[r->ocon_count] = r->ocons[i];
        r->ocons[r->ocon_count++].object = copy_of[o];
    }
    // A duplicated rig drives itself: variables reading duplicated objects read the copies (Blender remaps them).
    for (int i = 0; i < nd; i++) {
        int o = r->drivers[i].object;
        if (o < 0 || o >= count || copy_of[o] < 0) continue;
        if (!grow((void**)&r->drivers, &r->driver_cap, r->driver_count + 1, sizeof *r->drivers)) break;
        Driver* d = &r->drivers[r->driver_count];
        *d = r->drivers[i];
        if (!fcurve_copy(&d->curve, &r->drivers[i].curve)) break;
        d->object = copy_of[o];
        for (int v = 0; v < d->var_count; v++)
            for (int t = 0; t < 2; t++) {
                int to = d->vars[v].t[t].object;
                if (to >= 0 && to < count && copy_of[to] >= 0) d->vars[v].t[t].object = copy_of[to];
            }
        r->driver_count++;
    }
    int ni = r->interp_count; // I22: a duplicated mesh takes copies of its interpolators
    for (int i = 0; i < ni; i++) {
        int o = r->interps[i].object;
        if (o < 0 || o >= count || copy_of[o] < 0) continue;
        PoseInterp* one = NULL;
        int n1 = 0;
        if (!pose_interps_copy(&one, &n1, &r->interps[i], 1) || !one) break;
        if (!grow((void**)&r->interps, &r->interp_cap, r->interp_count + 1, sizeof *r->interps)) {
            pose_interps_free(one, 1);
            break;
        }
        one->object = copy_of[o];
        r->interps[r->interp_count++] = *one;
        free(one); // its poses went with the copy
    }
    rig_touch(s);
}

void rig_object_renamed(Scene* s, const char* from, const char* to) {
    if (!from || !from[0] || strcmp(from, to) == 0) return;
    // Constraint targets name their objects: in every armature's bones and in the object constraints.
    for (int a = 0; a < s->armature_cap; a++) {
        Armature* arm = &s->armatures[a];
        if (!arm->used) continue;
        for (int b = 0; b < arm->bone_count; b++)
            for (int k = 0; k < arm->bones[b].con_count; k++) {
                BoneConstraint* c = &arm->bones[b].cons[k];
                if (strcmp(c->target_obj, from) == 0) snprintf(c->target_obj, sizeof c->target_obj, "%s", to);
                if (strcmp(c->space_obj, from) == 0) snprintf(c->space_obj, sizeof c->space_obj, "%s", to);
            }
    }
    for (int i = 0; i < s->rig.ocon_count; i++) {
        BoneConstraint* c = &s->rig.ocons[i].c;
        if (strcmp(c->target_obj, from) == 0) snprintf(c->target_obj, sizeof c->target_obj, "%s", to);
        if (strcmp(c->space_obj, from) == 0) snprintf(c->space_obj, sizeof c->space_obj, "%s", to);
    }
    rig_touch(s);
}

static void rename_in_bone_cons(BoneConstraint* c, const char* obj_name, const char* from, const char* to) {
    if (strcmp(c->space_obj, obj_name) == 0 && strcmp(c->space_bone, from) == 0) // the custom space's bone
        snprintf(c->space_bone, sizeof c->space_bone, "%s", to);
    if (!c->target_obj[0] || strcmp(c->target_obj, obj_name) != 0) return; // own-armature names follow armature_rename_bone
    if (strcmp(c->target, from) == 0) snprintf(c->target, sizeof c->target, "%s", to);
    if (strcmp(c->pole, from) == 0) snprintf(c->pole, sizeof c->pole, "%s", to);
    if (constraint_uses_list(c->type)) con_list_rename(c, from, to);
}

void rig_bone_renamed(Scene* s, int object, const char* from, const char* to) {
    if (object < 0 || object >= s->object_count || !from[0] || strcmp(from, to) == 0) return;
    RigData* r = &s->rig;
    for (int i = 0; i < r->prop_count; i++)
        if (r->props[i].object == object && strcmp(r->props[i].bone, from) == 0)
            snprintf(r->props[i].bone, sizeof r->props[i].bone, "%s", to);
    for (int i = 0; i < r->driver_count; i++) {
        Driver* d = &r->drivers[i];
        if (d->object == object && strcmp(d->bone, from) == 0) snprintf(d->bone, sizeof d->bone, "%s", to);
        for (int v = 0; v < d->var_count; v++)
            for (int t = 0; t < 2; t++) {
                DriverTarget* tg = &d->vars[v].t[t];
                if (tg->object == object && strcmp(tg->bone, from) == 0) snprintf(tg->bone, sizeof tg->bone, "%s", to);
            }
    }
    // Constraints elsewhere that name this armature object and the bone.
    const char* oname = s->objects[object].name;
    const Armature* own = owner_armature(s, object);
    for (int a = 0; a < s->armature_cap; a++) {
        Armature* arm = &s->armatures[a];
        if (!arm->used) continue;
        for (int b = 0; b < arm->bone_count; b++)
            for (int k = 0; k < arm->bones[b].con_count; k++) {
                BoneConstraint* c = &arm->bones[b].cons[k];
                // the armature's own constraints naming itself explicitly are handled here too
                if (arm == own && !c->target_obj[0]) continue;
                rename_in_bone_cons(c, oname, from, to);
            }
    }
    for (int i = 0; i < r->ocon_count; i++) rename_in_bone_cons(&r->ocons[i].c, oname, from, to);
    for (int i = 0; i < r->interp_count; i++) { // I22: driver bones of the meshes this armature deforms
        PoseInterp* pi = &r->interps[i];
        if (pi->object < 0 || pi->object >= s->object_count || object_deform_armature(s, &s->objects[pi->object]) != object) continue;
        for (int k = 0; k < pi->bone_count; k++)
            if (strcmp(pi->bones[k], from) == 0) snprintf(pi->bones[k], sizeof pi->bones[k], "%s", to);
    }
    rig_touch(s);
}

void rig_bones_removed(Scene* s, int object) {
    const Armature* a = owner_armature(s, object);
    if (!a) return;
    RigData* r = &s->rig;
    int w = 0;
    for (int i = 0; i < r->prop_count; i++) {
        const CustomProp* p = &r->props[i];
        if (p->object == object && p->bone[0] && armature_find_bone(a, p->bone) < 0) continue;
        r->props[w++] = *p;
    }
    r->prop_count = w;
    w = 0;
    for (int i = 0; i < r->driver_count; i++) {
        Driver* d = &r->drivers[i];
        if (d->object == object && d->bone[0] && armature_find_bone(a, d->bone) < 0) {
            fcurve_free(&d->curve);
            continue;
        }
        if (w != i) r->drivers[w] = *d;
        w++;
    }
    r->driver_count = w;
    rig_touch(s);
}

// The Data API (data_api.h): a path of text to a property of the scene's data.
#include "data_api.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "armature.h"
#include "collection.h"
#include "colormgmt.h"
#include "i18n.h"
#include "camera.h"
#include "light.h"
#include "material.h"
#include "render.h"
#include "world.h"

DataValue data_number(double v) {
    DataValue d = { 'n', 1, { v, 0, 0, 0 }, "" };
    return d;
}
DataValue data_bool(bool v) {
    DataValue d = { 'b', 1, { v ? 1.0 : 0.0, 0, 0, 0 }, "" };
    return d;
}
DataValue data_text(const char* s) {
    DataValue d = { 's', 0, { 0, 0, 0, 0 }, "" };
    snprintf(d.text, sizeof d.text, "%s", s ? s : "");
    return d;
}
DataValue data_vec3(double x, double y, double z) {
    DataValue d = { 'v', 3, { x, y, z, 0 }, "" };
    return d;
}

DataValue data_parse(const char* text) {
    while (text && (*text == ' ' || *text == '\t')) text++;
    if (!text || !text[0]) return data_text("");
    if (strcmp(text, "true") == 0 || strcmp(text, "True") == 0) return data_bool(true);
    if (strcmp(text, "false") == 0 || strcmp(text, "False") == 0) return data_bool(false);
    // numbers: one, or several separated by commas or spaces (with or without parentheses)
    const char* p = text;
    if (*p == '(' || *p == '[') p++;
    DataValue v = { 'v', 0, { 0, 0, 0, 0 }, "" };
    bool numbers = true;
    while (*p && numbers) {
        char* end;
        double d = strtod(p, &end);
        if (end == p) {
            numbers = false;
            break;
        }
        if (v.n < 4) v.num[v.n] = d;
        v.n++;
        p = end;
        while (*p == ' ' || *p == ',' || *p == '\t') p++;
        if (*p == ')' || *p == ']') {
            p++;
            while (*p == ' ') p++;
            if (*p) numbers = false;
            break;
        }
    }
    if (numbers && v.n == 1) return data_number(v.num[0]);
    if (numbers && v.n >= 2 && v.n <= 4) return v;
    char buf[160];
    size_t len = strlen(text);
    if (len >= 2 && (text[0] == '"' || text[0] == '\'') && text[len - 1] == text[0]) {
        snprintf(buf, sizeof buf, "%.*s", (int)(len - 2 < sizeof buf - 1 ? len - 2 : sizeof buf - 1), text + 1);
        return data_text(buf);
    }
    return data_text(text);
}

void data_format(const DataValue* v, char* out, size_t cap) {
    if (v->type == 'n') snprintf(out, cap, "%g", v->num[0]);
    else if (v->type == 'b') snprintf(out, cap, "%s", v->num[0] != 0.0 ? "true" : "false");
    else if (v->type == 's') snprintf(out, cap, "\"%s\"", v->text);
    else {
        size_t n = (size_t)snprintf(out, cap, "(");
        for (int i = 0; i < v->n && n < cap; i++) n += (size_t)snprintf(out + n, cap - n, "%s%g", i ? ", " : "", v->num[i]);
        if (n < cap) snprintf(out + n, cap - n, ")");
    }
}

// --- the path -------------------------------------------------------------------------------------------------------------

typedef struct Step {
    char name[48];   // the word before the bracket ("objects", "location")
    bool indexed;    // there is a [ ]
    bool by_name;    // ["text"] rather than [3]
    int index;
    char key[96];
} Step;

// One step of the path ("objects[\"Cube\"]", ".location[2]", ".name"). False at a syntax error; *p goes past it.
static bool next_step(const char** p, Step* st) {
    const char* s = *p;
    memset(st, 0, sizeof *st);
    if (*s == '.') s++;
    size_t n = 0;
    while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') || (*s >= '0' && *s <= '9') || *s == '_') {
        if (n + 1 < sizeof st->name) st->name[n++] = *s;
        s++;
    }
    st->name[n] = '\0';
    if (n == 0) return false;
    if (*s == '[') {
        s++;
        st->indexed = true;
        if (*s == '"' || *s == '\'') {
            char q = *s++;
            size_t k = 0;
            while (*s && *s != q) {
                if (k + 1 < sizeof st->key) st->key[k++] = *s;
                s++;
            }
            st->key[k] = '\0';
            if (*s != q) return false;
            s++;
            st->by_name = true;
        } else {
            char* end;
            st->index = (int)strtol(s, &end, 10);
            if (end == s) return false;
            s = end;
        }
        if (*s != ']') return false;
        s++;
    }
    *p = s;
    return true;
}

typedef struct Access {
    Scene* s;
    bool write;
    DataValue* value; // read: filled; write: the value to put
    char* err;
    size_t err_cap;
} Access;

static bool fail(Access* a, const char* fmt, const char* what) {
    if (a->err && a->err_cap) snprintf(a->err, a->err_cap, fmt, what);
    return false;
}

static bool fail_with(Access* a, const char* fmt, const char* what, const char* more) {
    if (a->err && a->err_cap) snprintf(a->err, a->err_cap, fmt, what, more);
    return false;
}

// A number property: read or written (with a range when lo < hi).
static bool prop_num(Access* a, double* v_d, float* v_f, int* v_i, double lo, double hi, const char* name) {
    if (!a->write) {
        *a->value = data_number(v_d ? *v_d : v_f ? (double)*v_f : (double)*v_i);
        return true;
    }
    if (a->value->type != 'n') return fail(a, TR("\"%s\" espera um número"), name);
    double v = a->value->num[0];
    if (lo < hi && (v < lo || v > hi)) return fail(a, TR("\"%s\": valor fora do intervalo"), name);
    if (v_d) *v_d = v;
    else if (v_f) *v_f = (float)v;
    else *v_i = (int)lround(v);
    return true;
}

static bool prop_bool(Access* a, bool* v, const char* name) {
    if (!a->write) {
        *a->value = data_bool(*v);
        return true;
    }
    if (a->value->type != 'b' && a->value->type != 'n') return fail(a, TR("\"%s\" espera verdadeiro ou falso"), name);
    *v = a->value->num[0] != 0.0;
    return true;
}

// A vector of three floats, whole or one component (step->indexed).
static bool prop_vec3(Access* a, vec3* v, const Step* st) {
    float* f = &v->x;
    if (st->indexed) {
        if (st->by_name || st->index < 0 || st->index > 2) return fail(a, TR("\"%s\": o índice vai de 0 a 2"), st->name);
        return prop_num(a, NULL, &f[st->index], NULL, 0, 0, st->name);
    }
    if (!a->write) {
        *a->value = data_vec3(v->x, v->y, v->z);
        return true;
    }
    if (a->value->type != 'v' || a->value->n != 3) return fail(a, TR("\"%s\" espera três números"), st->name);
    for (int i = 0; i < 3; i++) f[i] = (float)a->value->num[i];
    return true;
}

static bool prop_text_ro(Access* a, const char* text, const char* name) {
    if (a->write) return fail(a, TR("\"%s\" é só de leitura"), name);
    *a->value = data_text(text);
    return true;
}

static bool read_only_num(Access* a, double v, const char* name) {
    if (a->write) return fail(a, TR("\"%s\" é só de leitura"), name);
    *a->value = data_number(v);
    return true;
}

static bool end_of_path(Access* a, const char* rest) {
    if (*rest) return fail(a, TR("o caminho continua depois da propriedade: \"%s\""), rest);
    return true;
}

// --- the kinds of data ----------------------------------------------------------------------------------------------------

static const char* const TYPE_NAMES[OBJ_TYPE_COUNT] = { "MESH", "CAMERA", "LIGHT", "ARMATURE", "EMPTY", "CURVE", "HAIR", "VOLUME", "GREASEPENCIL" };

static bool mesh_prop(Access* a, int index, const char* rest);

// A property with a fixed list of names (Blender's identifiers): the number it stands for. The error lists them.
static bool prop_enum(Access* a, int* v, const char* const* names, int count, const char* name) {
    if (!a->write) {
        *a->value = data_text(*v >= 0 && *v < count ? names[*v] : "?");
        return true;
    }
    for (int i = 0; i < count; i++)
        if (a->value->type == 's' && strcmp(a->value->text, names[i]) == 0) {
            *v = i;
            return true;
        }
    char list[200] = "";
    for (int i = 0, n = 0; i < count && n < (int)sizeof list - 1; i++)
        n += snprintf(list + n, sizeof list - (size_t)n, "%s%s", i ? ", " : "", names[i]);
    return fail_with(a, TR("\"%s\": um destes: %s"), name, list);
}

// A flag kept as an int (0 / 1).
static bool prop_int_bool(Access* a, int* v, const char* name) {
    bool on = *v != 0;
    if (!prop_bool(a, &on, name)) return false;
    if (a->write) *v = on;
    return true;
}

static bool prop_text_value(Access* a, const char* name, const char** out) {
    if (a->value->type != 's') return fail(a, TR("\"%s\" espera um texto"), name);
    *out = a->value->text;
    return true;
}

// --- cameras (camera.h): Blender's Camera and Camera.dof names; the ranges of the Camera panel ----------------------------
static bool camera_dof_prop(Access* a, Object* o, const char* p) {
    CameraSettings* c = &o->cam;
    if (strcmp(p, "use_dof") == 0) return prop_bool(a, &c->use_dof, p);
    if (strcmp(p, "focus_distance") == 0) return prop_num(a, NULL, &c->focus_distance, NULL, 0, 1e6, p);
    if (strcmp(p, "aperture_fstop") == 0) return prop_num(a, NULL, &c->fstop, NULL, 0.01, 10000, p);
    if (strcmp(p, "aperture_blades") == 0) return prop_num(a, NULL, NULL, &c->blades, -0.5, 16, p);
    if (strcmp(p, "aperture_rotation") == 0) return prop_num(a, NULL, &c->blade_rotation, NULL, -6.2832, 6.2832, p);
    if (strcmp(p, "aperture_ratio") == 0) return prop_num(a, NULL, &c->aperture_ratio, NULL, 0.01, 100, p);
    if (strcmp(p, "focus") == 0) // what the render uses: the focus object's depth, else focus_distance
        return read_only_num(a, scene_camera_focus(a->s, o), p);
    if (strcmp(p, "focus_object") == 0) {
        if (!a->write) {
            *a->value = data_text(c->focus_object);
            return true;
        }
        const char* name;
        if (!prop_text_value(a, p, &name)) return false;
        bool found = !name[0];
        for (int i = 0; i < a->s->object_count && !found; i++)
            found = &a->s->objects[i] != o && strcmp(a->s->objects[i].name, name) == 0;
        if (!found) return fail(a, TR("\"%s\": não há esse item"), name);
        snprintf(c->focus_object, sizeof c->focus_object, "%s", name);
        c->focus_bone[0] = '\0';
        return true;
    }
    if (strcmp(p, "focus_bone") == 0) {
        if (!a->write) {
            *a->value = data_text(c->focus_bone);
            return true;
        }
        const char* name;
        if (!prop_text_value(a, p, &name)) return false;
        bool found = !name[0];
        for (int i = 0; i < a->s->object_count && !found; i++) {
            const Object* fo = &a->s->objects[i];
            if (strcmp(fo->name, c->focus_object) != 0 || fo->type != OBJ_ARMATURE) continue;
            if (fo->armature >= 0 && fo->armature < a->s->armature_cap && a->s->armatures[fo->armature].used)
                found = armature_find_bone(&a->s->armatures[fo->armature], name) >= 0;
        }
        if (!found) return fail(a, TR("\"%s\": não há esse item"), name);
        snprintf(c->focus_bone, sizeof c->focus_bone, "%s", name);
        return true;
    }
    return fail(a, TR("objeto não tem a propriedade \"%s\""), p);
}

static bool camera_data_prop(Access* a, Object* o, const char* p, bool* known) {
    static const char* const types[] = { "PERSP", "ORTHO", "PANO" };
    static const char* const fits[] = { "AUTO", "HORIZONTAL", "VERTICAL" };
    static const char* const panos[CAM_PANO_COUNT] = { "EQUIRECTANGULAR", "FISHEYE_EQUIDISTANT", "FISHEYE_EQUISOLID", "MIRRORBALL",
                                                       "FISHEYE_LENS_POLYNOMIAL", "EQUIANGULAR_CUBEMAP_FACE", "CENTRAL_CYLINDRICAL" };
    CameraSettings* c = &o->cam;
    *known = true;
    if (strcmp(p, "lens") == 0) return prop_num(a, NULL, &o->cam_lens_mm, NULL, 1, 5000, p);
    if (strcmp(p, "type") == 0) return prop_enum(a, &c->type, types, 3, p);
    if (strcmp(p, "panorama_type") == 0) return prop_enum(a, &c->pano_type, panos, CAM_PANO_COUNT, p);
    if (strcmp(p, "sensor_fit") == 0) return prop_enum(a, &c->sensor_fit, fits, 3, p);
    if (strcmp(p, "sensor_width") == 0) return prop_num(a, NULL, &c->sensor_w, NULL, 1, 1000, p);
    if (strcmp(p, "sensor_height") == 0) return prop_num(a, NULL, &c->sensor_h, NULL, 1, 1000, p);
    if (strcmp(p, "shift_x") == 0) return prop_num(a, NULL, &c->shift_x, NULL, -10, 10, p);
    if (strcmp(p, "shift_y") == 0) return prop_num(a, NULL, &c->shift_y, NULL, -10, 10, p);
    if (strcmp(p, "ortho_scale") == 0) return prop_num(a, NULL, &c->ortho_scale, NULL, 0.001, 100000, p);
    if (strcmp(p, "fisheye_fov") == 0) return prop_num(a, NULL, &c->fisheye_fov, NULL, 0.1745, 6.2832, p);
    if (strcmp(p, "fisheye_lens") == 0) return prop_num(a, NULL, &c->fisheye_lens, NULL, 0.01, 100, p);
    if (strcmp(p, "clip_start") == 0 || strcmp(p, "clip_end") == 0) {
        bool start = p[5] == 's';
        if (!prop_num(a, NULL, start ? &c->clip_start : &c->clip_end, NULL, 1e-6, start ? 100000 : 1e9, p)) return false;
        if (a->write && c->clip_end <= c->clip_start) c->clip_end = c->clip_start * 1.001f + 1e-5f; // as the panel
        return true;
    }
    *known = false;
    return false;
}

// --- lights (light.h): Blender's names where it has them; the ranges of the Light panels --------------------------------
static bool collection_ref_prop(Access* a, int* coll_plus_one, const char* name) {
    if (!a->write) {
        *a->value = data_text(*coll_plus_one > 0 ? scene_coll_name(a->s, *coll_plus_one - 1) : "");
        return true;
    }
    const char* want;
    if (!prop_text_value(a, name, &want)) return false;
    int found = want[0] ? scene_coll_find(a->s, want) : -1;
    if (want[0] && found < 0) return fail(a, TR("\"%s\": não há esse item"), want);
    *coll_plus_one = found + 1;
    return true;
}

// Linking and the light group: of a light, or of a mesh that emits.
static bool emitter_prop(Access* a, Object* o, const char* p, bool* known) {
    LightSettings* lx = &o->lx;
    SceneLighting* L = &a->s->lighting;
    *known = true;
    if (strcmp(p, "receiver_collection") == 0) return collection_ref_prop(a, &lx->receivers, p);
    if (strcmp(p, "blocker_collection") == 0) return collection_ref_prop(a, &lx->blockers, p);
    if (strcmp(p, "receiver_exclude") == 0) return prop_bool(a, &lx->receivers_exclude, p);
    if (strcmp(p, "blocker_exclude") == 0) return prop_bool(a, &lx->blockers_exclude, p);
    if (strcmp(p, "light_group") == 0) { // a name that has no group yet makes one
        if (!a->write) {
            *a->value = data_text(lx->group > 0 && lx->group <= L->group_count ? L->groups[lx->group - 1].name : "");
            return true;
        }
        const char* want;
        if (!prop_text_value(a, p, &want)) return false;
        int g = want[0] ? lighting_group_find(L, want) : -1;
        if (want[0] && g < 0 && (g = lighting_group_add(L, want)) < 0) return fail(a, TR("\"%s\": valor fora do intervalo"), p);
        lx->group = g + 1;
        return true;
    }
    *known = false;
    return false;
}

static const char* file_base_name(const char* path) {
    const char* base = path;
    for (const char* q = path; *q; q++)
        if (*q == '/' || *q == '\\') base = q + 1;
    return base;
}

// The IES profile by the file name of one the scene already has: never a path from outside (nor its folder out).
static bool ies_prop(Access* a, LightSettings* lx, const char* p) {
    const SceneLighting* L = &a->s->lighting;
    if (!a->write) {
        const char* path = lighting_file_path(a->s, lx->ies);
        *a->value = data_text(path ? file_base_name(path) : "");
        return true;
    }
    const char* want;
    if (!prop_text_value(a, p, &want)) return false;
    if (!want[0]) {
        lx->ies = 0;
        return true;
    }
    char list[200] = "";
    int n = 0;
    for (int i = 0; i < L->file_count; i++) {
        if (L->files[i].kind != LIGHT_FILE_IES) continue;
        const char* base = file_base_name(L->files[i].path);
        if (strcmp(base, want) == 0) {
            lx->ies = i + 1;
            return true;
        }
        if (n < (int)sizeof list - 1) n += snprintf(list + n, sizeof list - (size_t)n, "%s%s", n ? ", " : "", base);
    }
    return fail_with(a, TR("\"%s\": um destes: %s"), p, list[0] ? list : TR("nenhum perfil IES na cena (abra o .ies pelo painel da luz)"));
}

// Gobos: the generated patterns (no file), "PATTERN" or "PATTERN:count:softness"; "" none.
static bool gobo_prop(Access* a, LightSettings* lx, const char* p) {
    static const char* const patterns[GOBO_PATTERN_COUNT] = { "WINDOW", "BLINDS", "LEAVES", "DOTS", "RING", "SOFTBOX", "STRIPES" };
    if (!a->write) {
        const char* path = lighting_file_path(a->s, lx->gobo);
        int k = 0, count = 0;
        float soft = 0;
        if (path && lighting_gobo_is_key(path) && sscanf(path + 5, "%d:%d:%f", &k, &count, &soft) == 3 && k >= 0 && k < GOBO_PATTERN_COUNT) {
            char text[64];
            snprintf(text, sizeof text, "%s:%d:%g", patterns[k], count, soft);
            *a->value = data_text(text);
        } else *a->value = data_text(path ? file_base_name(path) : "");
        return true;
    }
    const char* want;
    if (!prop_text_value(a, p, &want)) return false;
    if (!want[0]) {
        lx->gobo = 0;
        return true;
    }
    char word[24] = "";
    int count = 4;
    float soft = 0.1f;
    size_t len = strcspn(want, ":");
    if (len < sizeof word) memcpy(word, want, len);
    bool args_ok = true;
    if (want[len] == ':') args_ok = sscanf(want + len + 1, "%d:%f", &count, &soft) >= 1;
    for (int k = 0; k < GOBO_PATTERN_COUNT && args_ok && count >= 1 && count <= 64 && soft >= 0.0f && soft <= 1.0f; k++) {
        if (strcmp(word, patterns[k]) != 0) continue;
        char key[64];
        lighting_gobo_key(key, sizeof key, k, count, soft);
        int f = lighting_file_add(&a->s->lighting, key, LIGHT_FILE_GOBO);
        if (f < 0) return fail(a, TR("\"%s\": valor fora do intervalo"), p);
        lighting_gobo_register();
        lx->gobo = f + 1;
        return true;
    }
    return fail_with(a, TR("\"%s\": um destes: %s"), p,
                     "WINDOW, BLINDS, LEAVES, DOTS, RING, SOFTBOX, STRIPES (:count 1..64:softness 0..1)");
}

static bool light_volumetric_prop(Access* a, LightVolumetric* v, const char* p) {
    if (strcmp(p, "scatter") == 0) return prop_num(a, NULL, &v->scatter, NULL, 0, 1000, p);
    if (strcmp(p, "enabled") == 0) return prop_bool(a, &v->enabled, p);
    if (strcmp(p, "density") == 0) return prop_num(a, NULL, &v->density, NULL, 0, 100, p);
    if (strcmp(p, "range") == 0) return prop_num(a, NULL, &v->range, NULL, 0.01, 10000, p);
    if (strcmp(p, "anisotropy") == 0) return prop_num(a, NULL, &v->anisotropy, NULL, -0.99, 0.99, p);
    if (strcmp(p, "noise") == 0) return prop_num(a, NULL, &v->noise, NULL, -1e-6, 1, p);
    if (strcmp(p, "noise_scale") == 0) return prop_num(a, NULL, &v->noise_scale, NULL, 0.001, 1000, p);
    if (strcmp(p, "shadows") == 0) return prop_bool(a, &v->shadows, p);
    if (strcmp(p, "soft") == 0) return prop_num(a, NULL, &v->soft, NULL, -1e-6, 1, p);
    return fail(a, TR("objeto não tem a propriedade \"%s\""), p);
}

static bool light_extra_prop(Access* a, Object* o, const char* p, bool* known) {
    static const char* const shapes[] = { "SQUARE", "RECTANGLE", "DISK", "ELLIPSE" };
    LightSettings* lx = &o->lx;
    *known = true;
    if (strcmp(p, "exposure") == 0) return prop_num(a, NULL, &lx->exposure, NULL, -32, 32, p);
    if (strcmp(p, "temperature") == 0) return prop_num(a, NULL, &lx->temperature, NULL, 800, 20000, p);
    if (strcmp(p, "use_temperature") == 0) return prop_bool(a, &lx->use_temperature, p);
    if (strcmp(p, "normalize") == 0) return prop_bool(a, &lx->normalize, p);
    if (strcmp(p, "use_shadow") == 0) return prop_bool(a, &lx->cast_shadow, p);
    if (strcmp(p, "use_portal") == 0) return prop_bool(a, &lx->portal, p);
    if (strcmp(p, "spread") == 0) return prop_num(a, NULL, &lx->spread, NULL, 0.01745, 3.14160, p);
    if (strcmp(p, "shape") == 0) return prop_enum(a, &o->light_shape, shapes, 4, p);
    if (strcmp(p, "solo") == 0) return prop_bool(a, &lx->solo, p);
    if (strcmp(p, "ies") == 0) return ies_prop(a, lx, p);
    if (strcmp(p, "ies_normalize") == 0) return prop_bool(a, &lx->ies_normalize, p);
    if (strcmp(p, "gobo") == 0) return gobo_prop(a, lx, p);
    if (strcmp(p, "gobo_scale") == 0) return prop_num(a, NULL, &lx->gobo_scale, NULL, 0.01, 1000, p);
    if (strcmp(p, "gobo_rotation") == 0) return prop_num(a, NULL, &lx->gobo_rotation, NULL, -6.2832, 6.2832, p);
    *known = false;
    return false;
}

static bool object_prop(Access* a, int index, const char* rest) {
    Scene* s = a->s;
    Object* o = &s->objects[index];
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "objects[...]");
    const char* p = st.name;
    if (strcmp(p, "data") == 0 && o->type == OBJ_MESH && o->mesh >= 0 && o->mesh < s->mesh_cap && s->meshes[o->mesh].used)
        return mesh_prop(a, o->mesh, rest); // objects["Cube"].data.vertices[i].co: its mesh's, as meshes[i]
    bool in_data = strcmp(p, "data") == 0;
    if (in_data) { // Blender's objects["Light"].data.energy: the light's and camera's settings below
        if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "data");
        p = st.name;
        // data.dof.* of a camera, data.volumetric.* of a light
        bool dof = o->type == OBJ_CAMERA && strcmp(p, "dof") == 0;
        if (dof || (o->type == OBJ_LIGHT && strcmp(p, "volumetric") == 0)) {
            Step sub;
            if (!next_step(&rest, &sub)) return fail(a, TR("falta a propriedade depois de \"%s\""), p);
            if (!end_of_path(a, rest)) return false;
            return dof ? camera_dof_prop(a, o, sub.name) : light_volumetric_prop(a, &o->lx.vol, sub.name);
        }
    }
    if (!end_of_path(a, rest)) return false;
    if (strcmp(p, "color") == 0) return prop_vec3(a, (vec3*)o->color, &st); // the viewport color (Blender's 4 values: RGB here)
    bool known = false;
    // a camera's "type" is the projection only under data (objects["Cam"].type is the object's)
    if (o->type == OBJ_CAMERA && (in_data || strcmp(p, "type") != 0)) {
        bool ok = camera_data_prop(a, o, p, &known);
        if (known) return ok;
    }
    if (o->type == OBJ_LIGHT) {
        bool ok = light_extra_prop(a, o, p, &known);
        if (known) return ok;
    }
    if (o->type == OBJ_LIGHT || o->type == OBJ_MESH) {
        bool ok = emitter_prop(a, o, p, &known);
        if (known) return ok;
    }
    if (o->type == OBJ_LIGHT) {
        if (strcmp(p, "energy") == 0) return prop_num(a, NULL, &o->light_power_w, NULL, 0, 1e9, p);
        if (strcmp(p, "light_color") == 0) return prop_vec3(a, (vec3*)o->light_color, &st);
        if (strcmp(p, "shadow_soft_size") == 0) return prop_num(a, NULL, &o->light_radius, NULL, 0, 1e6, p);
        if (strcmp(p, "spot_size") == 0) return prop_num(a, NULL, &o->light_spot_size, NULL, 0.0174, 3.1416, p);
        if (strcmp(p, "spot_blend") == 0) return prop_num(a, NULL, &o->light_spot_blend, NULL, 0, 1, p);
        if (strcmp(p, "angle") == 0) return prop_num(a, NULL, &o->light_angle, NULL, 0, 3.1416, p);
        if (strcmp(p, "size") == 0) return prop_num(a, NULL, &o->light_size, NULL, 0, 1e6, p);
        if (strcmp(p, "size_y") == 0) return prop_num(a, NULL, &o->light_size_y, NULL, 0, 1e6, p);
        if (strcmp(p, "light_type") == 0) {
            static const char* const lt[] = { "POINT", "SUN", "SPOT", "AREA" };
            if (!a->write) {
                *a->value = data_text(o->light_type >= 0 && o->light_type < 4 ? lt[o->light_type] : "?");
                return true;
            }
            for (int i = 0; i < 4; i++)
                if (a->value->type == 's' && strcmp(a->value->text, lt[i]) == 0) {
                    o->light_type = i;
                    return true;
                }
            return fail(a, TR("\"%s\": POINT, SUN, SPOT ou AREA"), p);
        }
    }
    if (strcmp(p, "name") == 0) {
        if (!a->write) {
            *a->value = data_text(o->name);
            return true;
        }
        if (a->value->type != 's' || !a->value->text[0]) return fail(a, TR("\"%s\" espera um texto"), p);
        scene_rename_object(s, index, a->value->text);
        return true;
    }
    if (strcmp(p, "type") == 0) return prop_text_ro(a, o->type >= 0 && o->type < OBJ_TYPE_COUNT ? TYPE_NAMES[o->type] : "?", p);
    if (strcmp(p, "location") == 0) return prop_vec3(a, &o->loc, &st);
    if (strcmp(p, "rotation_euler") == 0) return prop_vec3(a, &o->rot, &st);
    if (strcmp(p, "scale") == 0) return prop_vec3(a, &o->scale, &st);
    if (strcmp(p, "select") == 0) return prop_bool(a, &o->selected, p);
    if (strcmp(p, "hide_render") == 0) return prop_bool(a, &o->hide_render, p);
    if (strcmp(p, "hide") == 0) {
        bool hide = o->hide;
        if (!prop_bool(a, &hide, p)) return false;
        if (a->write) object_set_hidden(s, index, hide);
        return true;
    }
    if (strcmp(p, "parent") == 0) return prop_text_ro(a, o->parent >= 0 && o->parent < s->object_count ? s->objects[o->parent].name : "", p);
    return fail(a, TR("objeto não tem a propriedade \"%s\""), p);
}

// --- the batch of writes (data_api.h) ---
typedef struct BatchMesh {
    int mesh; // Scene.meshes
    uint32_t* verts;
    uint32_t count, cap;
} BatchMesh;
static struct {
    Scene* s; // NULL: no batch
    BatchMesh* items;
    int count, cap;
} g_batch;

// Notes a vertex written in the batch. False (no batch for this scene, or no memory): the caller refreshes now.
static bool batch_vert(const Scene* s, int mesh, uint32_t vert) {
    if (g_batch.s != s || !s) return false;
    int i = g_batch.count - 1; // the same mesh as the last write is the usual case
    while (i >= 0 && g_batch.items[i].mesh != mesh) i--;
    if (i < 0) {
        if (g_batch.count == g_batch.cap) {
            int cap = g_batch.cap ? g_batch.cap * 2 : 8;
            BatchMesh* items = realloc(g_batch.items, sizeof *items * (size_t)cap);
            if (!items) return false;
            g_batch.items = items;
            g_batch.cap = cap;
        }
        i = g_batch.count++;
        g_batch.items[i] = (BatchMesh){ mesh, NULL, 0, 0 };
    }
    BatchMesh* b = &g_batch.items[i];
    if (b->count == b->cap) {
        uint32_t cap = b->cap ? b->cap * 2 : 64;
        uint32_t* verts = realloc(b->verts, sizeof *verts * (size_t)cap);
        if (!verts) return false;
        b->verts = verts;
        b->cap = cap;
    }
    b->verts[b->count++] = vert;
    return true;
}

void data_batch_begin(Scene* s) {
    if (!g_batch.s) g_batch.s = s;
}

int data_batch_end(Scene* s) {
    if (!s || g_batch.s != s) return 0;
    int refreshed = 0;
    for (int i = 0; i < g_batch.count; i++) {
        BatchMesh* b = &g_batch.items[i];
        if (b->count) {
            mesh_update_positions_verts(&s->meshes[b->mesh], b->verts, b->count);
            refreshed++;
        }
        free(b->verts);
    }
    free(g_batch.items);
    memset(&g_batch, 0, sizeof g_batch);
    return refreshed;
}

static bool mesh_prop(Access* a, int index, const char* rest) {
    Mesh* m = &a->s->meshes[index];
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "meshes[...]");
    const char* p = st.name;
    if (strcmp(p, "vertices") == 0 && st.indexed) { // vertices[i].co
        if (st.by_name || st.index < 0 || (uint32_t)st.index >= m->vert_count) return fail(a, TR("\"%s\": índice fora da lista"), p);
        Step co;
        if (!next_step(&rest, &co) || strcmp(co.name, "co") != 0) return fail(a, TR("vértice não tem a propriedade \"%s\""), co.name);
        if (!end_of_path(a, rest)) return false;
        if (!prop_vec3(a, &m->co[st.index], &co)) return false;
        // the normals and what is drawn follow: at once, or once per mesh at the end of a batch
        if (a->write && !batch_vert(a->s, index, (uint32_t)st.index)) mesh_rebuild(m);
        return true;
    }
    if (!end_of_path(a, rest)) return false;
    if (strcmp(p, "vertex_count") == 0) return read_only_num(a, (double)m->vert_count, p);
    if (strcmp(p, "face_count") == 0) return read_only_num(a, (double)m->face_count, p);
    if (strcmp(p, "loop_count") == 0) return read_only_num(a, (double)m->loop_count, p);
    return fail(a, TR("malha não tem a propriedade \"%s\""), p);
}

static bool material_prop(Access* a, int index, const char* rest) {
    Material* m = &a->s->materials[index];
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "materials[...]");
    if (!end_of_path(a, rest)) return false;
    const char* p = st.name;
    if (strcmp(p, "name") == 0) {
        if (!a->write) {
            *a->value = data_text(m->name);
            return true;
        }
        if (a->value->type != 's' || !a->value->text[0]) return fail(a, TR("\"%s\" espera um texto"), p);
        snprintf(m->name, sizeof m->name, "%s", a->value->text);
        return true;
    }
    int in = strcmp(p, "base_color") == 0 ? 0 : strcmp(p, "metallic") == 0 ? 1 : strcmp(p, "roughness") == 0 ? 2 : -1;
    if (in >= 0 && a->write) { // the Principled BSDF's own value (what the Material tab edits)
        int n = m->tree ? nodetree_surface_principled(m->tree) : -1;
        if (n < 0) return fail(a, TR("\"%s\": o material não tem um Principled BSDF na saída"), p);
        if (nodetree_input_link(m->tree, n, in) >= 0) return fail(a, TR("\"%s\": a entrada está ligada a outro node"), p);
        float* v = m->tree->nodes[n].in[in];
        if (in > 0) return prop_num(a, NULL, v, NULL, 0, 1, p);
        if (a->value->type != 'v' || (a->value->n != 3 && a->value->n != 4)) return fail(a, TR("\"%s\" espera três números"), p);
        for (int k = 0; k < 3; k++) v[k] = a->value->num[k] > 0.0 ? (float)a->value->num[k] : 0.0f;
        v[3] = a->value->n == 4 ? (float)a->value->num[3] : 1.0f;
        return true;
    }
    float color[3], metallic = 0, roughness = 0;
    material_viewport_pbr(m, color, &metallic, &roughness);
    if (in == 0) {
        *a->value = data_vec3(color[0], color[1], color[2]);
        return true;
    }
    if (in == 1) return read_only_num(a, metallic, p);
    if (in == 2) return read_only_num(a, roughness, p);
    return fail(a, TR("material não tem a propriedade \"%s\""), p);
}

static bool action_prop(Access* a, int index, const char* rest) {
    Action* act = &a->s->actions[index];
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "actions[...]");
    if (!end_of_path(a, rest)) return false;
    const char* p = st.name;
    bool ok = false, known = true;
    if (strcmp(p, "name") == 0) {
        if (!a->write) {
            *a->value = data_text(act->name);
            return true;
        }
        if (a->value->type != 's' || !a->value->text[0]) return fail(a, TR("\"%s\" espera um texto"), p);
        snprintf(act->name, sizeof act->name, "%s", a->value->text);
        ok = true;
    } else if (strcmp(p, "cyclic") == 0) ok = prop_bool(a, &act->cyclic, p);
    else if (strcmp(p, "use_frame_range") == 0) ok = prop_bool(a, &act->manual_range, p);
    else if (strcmp(p, "frame_start") == 0) ok = prop_num(a, NULL, &act->range_start, NULL, 0, 0, p);
    else if (strcmp(p, "frame_end") == 0) ok = prop_num(a, NULL, &act->range_end, NULL, 0, 0, p);
    else if (strcmp(p, "curve_count") == 0) return read_only_num(a, (double)act->curve_count, p);
    else known = false;
    if (!known) return fail(a, TR("ação não tem a propriedade \"%s\""), p);
    if (ok && a->write) action_touch(act);
    return ok;
}

static bool bone_prop(Access* a, Armature* arm, int index, const char* rest) {
    Bone* b = &arm->bones[index];
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "bones[...]");
    if (!end_of_path(a, rest)) return false;
    const char* p = st.name;
    if (strcmp(p, "name") == 0) return prop_text_ro(a, b->name, p);
    if (strcmp(p, "head") == 0) return prop_vec3(a, &b->head, &st);
    if (strcmp(p, "tail") == 0) return prop_vec3(a, &b->tail, &st);
    if (strcmp(p, "roll") == 0) return prop_num(a, NULL, &b->roll, NULL, 0, 0, p);
    if (strcmp(p, "use_deform") == 0) return prop_bool(a, &b->deform, p);
    if (strcmp(p, "use_connect") == 0) return prop_bool(a, &b->connected, p);
    if (strcmp(p, "parent") == 0) return prop_text_ro(a, b->parent >= 0 && b->parent < arm->bone_count ? arm->bones[b->parent].name : "", p);
    return fail(a, TR("osso não tem a propriedade \"%s\""), p);
}

static bool armature_prop(Access* a, int index, const char* rest) {
    Armature* arm = &a->s->armatures[index];
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "armatures[...]");
    const char* p = st.name;
    if (strcmp(p, "bones") == 0 && st.indexed) {
        int bone = -1;
        if (st.by_name) {
            for (int i = 0; i < arm->bone_count; i++)
                if (strcmp(arm->bones[i].name, st.key) == 0) bone = i;
        } else if (st.index >= 0 && st.index < arm->bone_count) bone = st.index;
        if (bone < 0) return fail(a, TR("\"%s\": não há esse item"), st.by_name ? st.key : p);
        return bone_prop(a, arm, bone, rest);
    }
    if (!end_of_path(a, rest)) return false;
    if (strcmp(p, "bone_count") == 0) return read_only_num(a, (double)arm->bone_count, p);
    if (strcmp(p, "show_names") == 0) return prop_bool(a, &arm->show_names, p);
    if (strcmp(p, "show_axes") == 0) return prop_bool(a, &arm->show_axes, p);
    return fail(a, TR("armature não tem a propriedade \"%s\""), p);
}

// scene.render.world_color / world_strength: through world_set_color (data_api.h). What the write does not name (the
// other components, the strength) comes from the World tree's Background, which is what renders, not from the Solid
// view's copy in RenderSettings (the node editor changes the tree only).
static bool world_prop(Access* a, const Step* st, bool color) {
    RenderSettings* r = &a->s->render;
    if (!a->write) return color ? prop_vec3(a, (vec3*)r->world_color, st) : prop_num(a, NULL, &r->world_strength, NULL, 0, 1e6, st->name);
    World* w = &a->s->world;
    int bg = w->tree ? world_background_node(w->tree) : -1;
    const float* now = bg >= 0 ? w->tree->nodes[bg].in[0] : r->world_color;
    vec3 rgb = v3(now[0], now[1], now[2]);
    float strength = bg >= 0 ? w->tree->nodes[bg].in[1][0] : r->world_strength;
    if (!(color ? prop_vec3(a, &rgb, st) : prop_num(a, NULL, &strength, NULL, 0, 1e6, st->name))) return false;
    world_set_color(w, r, &rgb.x, strength);
    return true;
}

// Color Management by Blender's names (colormgmt.h). The error lists what is accepted.
static bool view_prop(Access* a, RenderSettings* r, const char* name) {
    if (!a->write) {
        *a->value = data_text(cm_view_name(r->view_transform));
        return true;
    }
    int v = a->value->type == 's' ? cm_view_from_name(a->value->text) : -1;
    if (v < 0) {
        char list[200] = "";
        for (int i = 0, n = 0; i < VIEW_COUNT && n < (int)sizeof list - 1; i++)
            n += snprintf(list + n, sizeof list - (size_t)n, "%s%s", i ? ", " : "", cm_view_name(i));
        return fail_with(a, TR("\"%s\": um destes: %s"), name, list);
    }
    r->view_transform = v;
    return true;
}

static bool look_prop(Access* a, RenderSettings* r, const char* name) {
    if (!a->write) {
        *a->value = data_text(cm_look_name(r->view_transform, r->look));
        return true;
    }
    int look = a->value->type == 's' ? cm_look_from_name(a->value->text) : -1;
    if (look < 0 || !cm_view_has_look(r->view_transform, look)) {
        char list[200] = "";
        for (int i = 0, n = 0; i < LOOK_COUNT && n < (int)sizeof list - 1; i++)
            if (cm_view_has_look(r->view_transform, i))
                n += snprintf(list + n, sizeof list - (size_t)n, "%s%s", n ? ", " : "", cm_look_name(r->view_transform, i));
        return fail_with(a, TR("\"%s\": um destes: %s"), name, list);
    }
    r->look = look;
    return true;
}

// scene.camera: the camera object's name, "" none (Scene.camera; the shots and the camera markers come before it).
static bool camera_prop(Access* a, const char* name) {
    Scene* s = a->s;
    if (!a->write) {
        *a->value = data_text(s->camera);
        return true;
    }
    if (a->value->type != 's') return fail(a, TR("\"%s\" espera um texto"), name);
    if (!a->value->text[0]) {
        scene_set_camera(s, -1);
        return true;
    }
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].type == OBJ_CAMERA && strcmp(s->objects[i].name, a->value->text) == 0) {
            scene_set_camera(s, i);
            return true;
        }
    return fail(a, TR("não há câmera chamada \"%s\""), a->value->text);
}

// The Render properties' light paths, sampling, film and motion blur (ranges of the panel).
static bool render_more_prop(Access* a, RenderSettings* r, const char* p, bool* known) {
    static const char* const devices[] = { "CPU", "GPU" };
    static const char* const prefilters[] = { "NONE", "FAST", "ACCURATE" };
    static const char* const filters[] = { "BOX", "GAUSSIAN", "BLACKMAN_HARRIS" };
    static const char* const positions[] = { "START", "CENTER", "END" };
    struct { const char* name; int* v; double lo, hi; } ints[] = {
        { "max_bounces", &r->max_bounces, -0.5, 32 },
        { "diffuse_bounces", &r->diffuse_bounces, -0.5, 32 },
        { "glossy_bounces", &r->glossy_bounces, -0.5, 32 },
        { "transmission_bounces", &r->transmission_bounces, -0.5, 32 },
        { "volume_bounces", &r->volume_bounces, -0.5, 32 },
        { "transparent_max_bounces", &r->transparent_bounces, -0.5, 64 },
        { "adaptive_min_samples", &r->x_min_samples, 1, 65536 },
        { "volume_max_steps", &r->volume_max_steps, 1, 65536 },
        { "irradiance_cache_passes", &r->x_cache_passes, 1, 256 },
    };
    struct { const char* name; float* v; double lo, hi; } floats[] = {
        { "adaptive_threshold", &r->x_threshold, -1e-9, 1 },
        { "filter_width", &r->filter_width, 0.01, 10 },
        { "volume_step", &r->volume_step, 0.001, 100 },
        { "gamma", &r->gamma, 0.01, 5 },
        { "motion_blur_shutter", &r->mb_shutter, 0.001, 8 },
        { "irradiance_cache_radius", &r->x_cache_radius, 1, 64 },
    };
    *known = true;
    for (size_t i = 0; i < sizeof ints / sizeof ints[0]; i++)
        if (strcmp(p, ints[i].name) == 0) return prop_num(a, NULL, NULL, ints[i].v, ints[i].lo, ints[i].hi, p);
    for (size_t i = 0; i < sizeof floats / sizeof floats[0]; i++)
        if (strcmp(p, floats[i].name) == 0) return prop_num(a, NULL, floats[i].v, NULL, floats[i].lo, floats[i].hi, p);
    if (strcmp(p, "device") == 0) return prop_enum(a, &r->device, devices, 2, p);
    if (strcmp(p, "use_denoising") == 0) return prop_int_bool(a, &r->denoise, p);
    if (strcmp(p, "denoising_prefilter") == 0) return prop_enum(a, &r->denoise_prefilter, prefilters, 3, p);
    if (strcmp(p, "use_adaptive_sampling") == 0) return prop_int_bool(a, &r->adaptive, p); // Render X: always, by the threshold
    if (strcmp(p, "filter_type") == 0) return prop_enum(a, &r->filter_type, filters, 3, p);
    if (strcmp(p, "use_light_tree") == 0) return prop_int_bool(a, &r->light_tree, p);
    if (strcmp(p, "use_irradiance_cache") == 0) return prop_int_bool(a, &r->x_gi_cache, p);
    if (strcmp(p, "use_motion_blur") == 0) return prop_bool(a, &r->motion_blur, p);
    if (strcmp(p, "motion_blur_position") == 0) return prop_enum(a, &r->mb_position, positions, 3, p);
    *known = false;
    return false;
}

static bool render_prop(Access* a, const char* rest) {
    RenderSettings* r = &a->s->render;
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "render");
    if (!end_of_path(a, rest)) return false;
    const char* p = st.name;
    if (strcmp(p, "resolution_x") == 0) return prop_num(a, NULL, NULL, &r->res_x, 4, 65536, p);
    if (strcmp(p, "resolution_y") == 0) return prop_num(a, NULL, NULL, &r->res_y, 4, 65536, p);
    if (strcmp(p, "resolution_percentage") == 0) return prop_num(a, NULL, NULL, &r->res_percent, 1, 1000, p);
    if (strcmp(p, "samples") == 0) return prop_num(a, NULL, NULL, &r->samples, 1, 1000000, p);
    if (strcmp(p, "world_color") == 0) return world_prop(a, &st, true);
    if (strcmp(p, "world_strength") == 0) return world_prop(a, &st, false);
    if (strcmp(p, "film_transparent") == 0) return prop_bool(a, &r->film_transparent, p);
    if (strcmp(p, "exposure") == 0) return prop_num(a, NULL, &r->exposure, NULL, -32, 32, p);
    if (strcmp(p, "view_transform") == 0) return view_prop(a, r, p);
    if (strcmp(p, "look") == 0) return look_prop(a, r, p);
    if (strcmp(p, "engine") == 0) {
        static const char* const names[] = { "RAY_TRACING", "RENDER_X", "REAL_TIME" }; // RenderEngine
        if (!a->write) {
            *a->value = data_text(r->engine >= 0 && r->engine < 3 ? names[r->engine] : "?");
            return true;
        }
        for (int i = 0; i < 3; i++)
            if (a->value->type == 's' && strcmp(a->value->text, names[i]) == 0) {
                r->engine = i;
                return true;
            }
        return fail(a, TR("\"%s\": RAY_TRACING, RENDER_X ou REAL_TIME"), p);
    }
    bool known = false;
    bool ok = render_more_prop(a, r, p, &known);
    if (known) return ok;
    return fail(a, TR("a cena não tem a propriedade \"%s\""), p);
}

static bool scene_prop(Access* a, const char* rest) {
    Scene* s = a->s;
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("falta a propriedade depois de \"%s\""), "scene");
    if (strcmp(st.name, "render") == 0 && !st.indexed) return render_prop(a, rest);
    if (!end_of_path(a, rest)) return false;
    const char* p = st.name;
    if (strcmp(p, "camera") == 0) return camera_prop(a, p);
    if (strcmp(p, "render_camera") == 0) { // the one a render uses now: shots, markers and takes come before scene.camera
        int cam = render_find_camera(s);
        return prop_text_ro(a, cam >= 0 ? s->objects[cam].name : "", p);
    }
    if (strcmp(p, "frame_current") == 0)return prop_num(a, NULL, NULL, &s->frame_current, 0, 1048574, p);
    if (strcmp(p, "frame_start") == 0) return prop_num(a, NULL, NULL, &s->frame_start, 0, 1048574, p);
    if (strcmp(p, "frame_end") == 0) return prop_num(a, NULL, NULL, &s->frame_end, 0, 1048574, p);
    if (strcmp(p, "fps") == 0) return prop_num(a, NULL, &s->fps, NULL, 1, 1000, p);
    if (strcmp(p, "object_count") == 0) return read_only_num(a, (double)s->object_count, p);
    return fail(a, TR("a cena não tem a propriedade \"%s\""), p);
}

// The slot a step names in a collection: by name, or by number: the slot's own index in the Scene's array (meshes[i] is
// get_object's mesh.index), which must be in use. Free slots keep their numbers, so the used ones may have gaps.
static int find_slot(Access* a, const Step* st, int count, bool (*used)(const Scene*, int), const char* (*name)(const Scene*, int)) {
    const Scene* s = a->s;
    if (!st->indexed) return -1;
    if (st->by_name) {
        for (int i = 0; i < count; i++)
            if ((!used || used(s, i)) && name && strcmp(name(s, i), st->key) == 0) return i;
        return -1;
    }
    return st->index >= 0 && st->index < count && (!used || used(s, st->index)) ? st->index : -1;
}

static const char* object_name(const Scene* s, int i) { return s->objects[i].name; }
static const char* material_name(const Scene* s, int i) { return s->materials[i].name; }
static const char* action_name(const Scene* s, int i) { return s->actions[i].name; }
static bool mesh_used(const Scene* s, int i) { return s->meshes[i].used; }
static bool action_used(const Scene* s, int i) { return s->actions[i].used; }
static bool armature_used(const Scene* s, int i) { return s->armatures[i].used; }

static bool access(Access* a, const char* path) {
    if (a->err && a->err_cap) a->err[0] = '\0';
    Scene* s = a->s;
    const char* rest = path ? path : "";
    while (*rest == ' ') rest++;
    Step st;
    if (!next_step(&rest, &st)) return fail(a, TR("caminho de dados inválido: \"%s\""), path ? path : "");
    if (strcmp(st.name, "scene") == 0 && !st.indexed) return scene_prop(a, rest);
    int slot = -1;
    if (strcmp(st.name, "objects") == 0) {
        slot = find_slot(a, &st, s->object_count, NULL, object_name);
        if (slot >= 0) return object_prop(a, slot, rest);
    } else if (strcmp(st.name, "meshes") == 0) {
        slot = find_slot(a, &st, s->mesh_cap, mesh_used, NULL);
        if (slot >= 0) return mesh_prop(a, slot, rest);
    } else if (strcmp(st.name, "materials") == 0) {
        slot = find_slot(a, &st, s->material_count, NULL, material_name);
        if (slot >= 0) return material_prop(a, slot, rest);
    } else if (strcmp(st.name, "actions") == 0) {
        slot = find_slot(a, &st, s->action_cap, action_used, action_name);
        if (slot >= 0) return action_prop(a, slot, rest);
    } else if (strcmp(st.name, "armatures") == 0) {
        slot = find_slot(a, &st, s->armature_cap, armature_used, NULL);
        if (slot >= 0) return armature_prop(a, slot, rest);
    } else {
        return fail(a, TR("não há dados chamados \"%s\" (objects, meshes, materials, actions, armatures, scene)"), st.name);
    }
    return fail(a, TR("\"%s\": não há esse item"), st.by_name ? st.key : st.name);
}

bool data_get(const Scene* s, const char* path, DataValue* out, char* err, size_t err_cap) {
    Access a = { (Scene*)s, false, out, err, err_cap };
    memset(out, 0, sizeof *out);
    return access(&a, path);
}

bool data_set(Scene* s, const char* path, const DataValue* value, char* err, size_t err_cap) {
    DataValue v = *value;
    Access a = { s, true, &v, err, err_cap };
    return access(&a, path);
}

#define DATA_PROPS_MAX 96 // per kind (api_ref.c and script.c ask for them all)

int data_properties(const char* kind, const char** out, int cap) {
    static const struct {
        const char* kind;
        const char* props[DATA_PROPS_MAX];
    } table[] = {
        { "scene", { "frame_current", "frame_start", "frame_end", "fps", "object_count (read only)", "render.engine", "render.samples",
                     "render.resolution_x", "render.resolution_y", "render.resolution_percentage", "render.world_color",
                     "render.world_strength", "render.film_transparent", "camera", "render.exposure", "render.view_transform", "render.look",
                     "render_camera (read only)", "render.device", "render.max_bounces", "render.diffuse_bounces", "render.glossy_bounces",
                     "render.transmission_bounces", "render.volume_bounces", "render.transparent_max_bounces", "render.use_denoising",
                     "render.denoising_prefilter", "render.use_adaptive_sampling", "render.adaptive_min_samples", "render.adaptive_threshold",
                     "render.filter_type", "render.filter_width", "render.use_light_tree", "render.volume_step", "render.volume_max_steps",
                     "render.gamma", "render.use_motion_blur", "render.motion_blur_shutter", "render.motion_blur_position",
                     "render.use_irradiance_cache", "render.irradiance_cache_radius", "render.irradiance_cache_passes" } },
        { "objects", { "name", "type (read only)", "location", "rotation_euler", "scale", "select", "hide", "hide_render", "parent (read only)",
                       "color", "data.energy (lights)", "data.light_color (lights)", "data.light_type (lights)", "data.shadow_soft_size (lights)",
                       "data.spot_size (lights)", "data.spot_blend (lights)", "data.angle (lights)", "data.size (lights)", "data.size_y (lights)",
                       "data.lens (cameras)", "data.vertices[i].co (meshes)", "data.vertex_count (meshes, read only)",
                       // cameras
                       "data.type (cameras)", "data.panorama_type (cameras)", "data.sensor_width (cameras)", "data.sensor_height (cameras)",
                       "data.sensor_fit (cameras)", "data.shift_x (cameras)", "data.shift_y (cameras)", "data.clip_start (cameras)",
                       "data.clip_end (cameras)", "data.ortho_scale (cameras)", "data.fisheye_fov (cameras)", "data.fisheye_lens (cameras)",
                       "data.dof.use_dof (cameras)", "data.dof.focus_object (cameras)", "data.dof.focus_bone (cameras)",
                       "data.dof.focus_distance (cameras)", "data.dof.focus (cameras, read only)", "data.dof.aperture_fstop (cameras)",
                       "data.dof.aperture_blades (cameras)", "data.dof.aperture_rotation (cameras)", "data.dof.aperture_ratio (cameras)",
                       // lights
                       "data.exposure (lights)", "data.use_temperature (lights)", "data.temperature (lights)", "data.normalize (lights)",
                       "data.use_shadow (lights)", "data.use_portal (lights)", "data.spread (lights)", "data.shape (lights)",
                       "data.solo (lights)", "data.ies (lights)", "data.ies_normalize (lights)", "data.gobo (lights)",
                       "data.gobo_scale (lights)", "data.gobo_rotation (lights)", "data.light_group (lights and meshes)",
                       "data.receiver_collection (lights and meshes)", "data.receiver_exclude (lights and meshes)",
                       "data.blocker_collection (lights and meshes)", "data.blocker_exclude (lights and meshes)",
                       "data.volumetric.scatter (lights)", "data.volumetric.enabled (lights)", "data.volumetric.density (lights)",
                       "data.volumetric.range (lights)", "data.volumetric.anisotropy (lights)", "data.volumetric.noise (lights)",
                       "data.volumetric.noise_scale (lights)", "data.volumetric.shadows (lights)", "data.volumetric.soft (lights)" } },
        { "meshes", { "vertex_count (read only)", "face_count (read only)", "loop_count (read only)", "vertices[i].co" } },
        { "materials", { "name", "base_color", "metallic", "roughness" } },
        { "actions", { "name", "cyclic", "use_frame_range", "frame_start", "frame_end", "curve_count (read only)" } },
        { "armatures", { "bone_count (read only)", "show_names", "show_axes", "bones[i]" } },
        { "bones", { "name (read only)", "head", "tail", "roll", "use_deform", "use_connect", "parent (read only)" } },
    };
    for (size_t t = 0; kind && t < sizeof table / sizeof table[0]; t++) {
        if (strcmp(table[t].kind, kind) != 0) continue;
        int n = 0;
        for (int i = 0; i < DATA_PROPS_MAX && table[t].props[i]; i++) {
            if (out && n < cap) out[n] = table[t].props[i];
            n++;
        }
        return n;
    }
    return 0;
}

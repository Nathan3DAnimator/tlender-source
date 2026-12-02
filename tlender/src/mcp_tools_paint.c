// MCP tools, F9: the texture painting tools (mcp_tool_util.h, mcp_paint.h). F9a: texture_create, texture_layer and
// get_texture; F9b: paint; F9c: decal; F9d: bake_maps; and image_create. The images are the texturing project's (texpaint.h): in memory, saved inside the
// .tlend, never a path.
#include "image_hdr.h"
#include "mcp_tool_util.h"

#include "hair.h"
#include "image.h"
#include "imagelib.h"
#include "io_gltf_internal.h"
#include "packfile.h"
#include "mcp_mesh.h"
#include "mcp_paint.h"
#include "mesh.h"
#include "nodes.h"
#include "platform.h"
#include "scene.h"
#include "texcomp.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _MSC_VER
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

#define PAINT_DEF_RES 1024
#define PAINT_MIN_RES 128
#define PAINT_MAX_SETS 16                                  // material slots of one project
#define PAINT_MAX_PROJECT_TEXELS ((size_t)4 * 4096 * 4096) // sets x resolution^2
#define PAINT_MAX_LAYERS 64                                // of a set

#define S_OBJ "{\"type\":\"object\",\"properties\":{"
#define REQ(list) "},\"required\":[" list "]}"
#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_NUM(n, d) "\"" n "\":{\"type\":\"number\",\"description\":\"" d "\"}"
#define P_BOOL(n, d) "\"" n "\":{\"type\":\"boolean\",\"description\":\"" d "\"}"
#define P_ANY(n, d) "\"" n "\":{\"description\":\"" d "\"}"
#define P_SET P_ANY("set", "texture set: name or material slot index; default the active one")

// --- Arguments ------------------------------------------------------------------------------------------------------

static bool known_keys(McpCall* c, const char* tool, const char* const* keys) {
    for (uint32_t i = 0; i < c->args->count; i++) {
        bool known = false;
        for (int k = 0; keys[k]; k++) known |= strcmp(c->args->members[i].key, keys[k]) == 0;
        if (!known) {
            char list[240] = "";
            for (int k = 0; keys[k]; k++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", keys[k]);
            mcp_fail(c, "%s has no \"%s\"; it takes:%s", tool, c->args->members[i].key, list);
            return false;
        }
    }
    return true;
}

static void channel_list(const TexSet* t, char* out, size_t cap) { // the set's enabled channels (t NULL: all)
    out[0] = '\0';
    for (int i = 0; i < TCH_COUNT; i++)
        if (!t || t->ch[i].on) snprintf(out + strlen(out), cap - strlen(out), " %s", texchannel_def(i)->id);
}

// The channel named `name` among the set's enabled ones; -1 after mcp_fail.
static int need_channel(McpCall* c, const TexSet* t, const char* name) {
    int ch = texchannel_find(name);
    if (ch >= 0 && t->ch[ch].on) return ch;
    char list[480];
    channel_list(t, list, sizeof list);
    mcp_fail(c, "the set has no \"%.40s\" channel (texture_create channels chooses them); it has:%s", name, list);
    return -1;
}

// A channel's value as the brush stores it: one number for a gray channel, [r,g,b] for a color or the normal. 0..1
// (color channels sRGB, what a color picker shows), height -1..1. `what` names the argument in the error.
static bool channel_value(McpCall* c, const JsonValue* v, int ch, const char* what, float out[3]) {
    const TexChannelDef* d = texchannel_def(ch);
    double lo = ch == TCH_HEIGHT ? -1.0 : 0.0;
    if (d->kind == TCK_GRAY) {
        if (v->type == JSON_NUMBER && v->num >= lo && v->num <= 1.0) {
            out[0] = out[1] = out[2] = (float)v->num;
            return true;
        }
        mcp_fail(c, "%s is a number from %g to 1", what, lo);
        return false;
    }
    bool ok = v->type == JSON_ARRAY && v->count == 3;
    for (int k = 0; ok && k < 3; k++) {
        ok = v->items[k].type == JSON_NUMBER && v->items[k].num >= 0.0 && v->items[k].num <= 1.0;
        if (ok) out[k] = (float)v->items[k].num;
    }
    if (!ok) mcp_fail(c, "%s is [r,g,b], each 0 to 1 (sRGB, as a color picker shows)", what);
    return ok;
}

// The object's texturing project and the set of "set"; false after mcp_fail.
static bool need_set(McpCall* c, int* obj, TexProject** p, TexSet** t) {
    int mesh;
    if (!mcp_need_mesh(c, "object", false, obj, &mesh)) return false;
    Scene* s = c->host->scene;
    *p = texproject_of(s, &s->objects[*obj]);
    if (!*p || !(*p)->set_count) {
        mcp_fail(c, "\"%s\" has no texture yet: call texture_create first", s->objects[*obj].name);
        return false;
    }
    const JsonValue* v = mcp_arg(c, "set");
    int found = -1;
    if (!v) found = (*p)->active_set >= 0 && (*p)->active_set < (*p)->set_count ? (*p)->active_set : 0;
    else if (v->type == JSON_NUMBER) {
        for (int i = 0; i < (*p)->set_count; i++)
            if (v->num == (double)(*p)->sets[i].slot) found = i;
    } else if (v->type == JSON_STRING) {
        for (int i = 0; i < (*p)->set_count && found < 0; i++)
            if (strcmp((*p)->sets[i].name, v->str) == 0) found = i;
        for (int i = 0; i < (*p)->set_count && found < 0; i++)
            if (strcasecmp((*p)->sets[i].name, v->str) == 0) found = i;
    }
    if (found < 0) {
        char list[600] = "";
        for (int i = 0; i < (*p)->set_count && strlen(list) + 90 < sizeof list; i++)
            snprintf(list + strlen(list), sizeof list - strlen(list), " %d \"%s\"", (*p)->sets[i].slot, (*p)->sets[i].name);
        mcp_fail(c, "no such texture set: \"set\" is a name or a material slot of:%s", list);
        return false;
    }
    *t = &(*p)->sets[found];
    return true;
}

// A layer by name or index (0 = the top); -1 after mcp_fail.
static int need_layer(McpCall* c, const TexSet* t, const JsonValue* v) {
    if (v->type == JSON_NUMBER && v->num >= 0 && v->num < t->layer_count && v->num == floor(v->num)) return (int)v->num;
    if (v->type == JSON_STRING) {
        for (int i = 0; i < t->layer_count; i++)
            if (strcmp(t->layers[i].name, v->str) == 0) return i;
        for (int i = 0; i < t->layer_count; i++)
            if (strcasecmp(t->layers[i].name, v->str) == 0) return i;
    }
    char list[600] = "";
    for (int i = 0; i < t->layer_count && strlen(list) + 90 < sizeof list; i++)
        snprintf(list + strlen(list), sizeof list - strlen(list), " %d \"%s\"", i, t->layers[i].name);
    char got[80] = "";
    if (v->type == JSON_STRING) snprintf(got, sizeof got, " \"%.60s\"", v->str);
    else if (v->type == JSON_NUMBER) snprintf(got, sizeof got, " %g", v->num);
    mcp_fail(c, "no layer%s in the set: a layer is a name or an index (0 = top) of:%s", got, list);
    return -1;
}

// --- Answers --------------------------------------------------------------------------------------------------------

static const char* const k_layer_types[TLT_COUNT] = { "paint", "fill", "folder", "instance" };

static void jw_layers(JsonWriter* w, const TexSet* t) { // top first
    jw_key(w, "layers");
    jw_arr_begin(w);
    for (int i = 0; i < t->layer_count; i++) {
        const TexLayer* l = &t->layers[i];
        jw_obj_begin(w);
        jw_kstr(w, "name", l->name);
        jw_kstr(w, "type", l->type < TLT_COUNT ? k_layer_types[l->type] : "?");
        jw_kbool(w, "visible", l->visible);
        if (i == t->active) jw_kbool(w, "active", true);
        if (l->has_mask) jw_kbool(w, "mask", true);
        jw_obj_end(w);
    }
    jw_arr_end(w);
}

static void jw_project(JsonWriter* w, const Scene* s, const Object* o, const TexProject* p) {
    jw_key(w, "project");
    jw_int(w, p->uid);
    jw_key(w, "sets");
    jw_arr_begin(w);
    for (int i = 0; i < p->set_count; i++) {
        const TexSet* t = &p->sets[i];
        int mi = object_material(o, t->slot);
        jw_obj_begin(w);
        jw_kstr(w, "name", t->name);
        jw_key(w, "slot");
        jw_int(w, t->slot);
        jw_kstr(w, "material", mi >= 0 ? s->materials[mi].name : "");
        jw_key(w, "size");
        jw_arr_begin(w);
        jw_int(w, t->width);
        jw_int(w, t->height);
        jw_arr_end(w);
        jw_key(w, "channels");
        jw_arr_begin(w);
        for (int ch = 0; ch < TCH_COUNT; ch++)
            if (t->ch[ch].on) jw_str(w, texchannel_def(ch)->id);
        jw_arr_end(w);
        jw_layers(w, t);
        jw_key(w, "images"); // the keys of the material's Image Texture nodes (edit_material takes them as "image")
        jw_obj_begin(w);
        for (int ch = 0; ch < TCH_COUNT; ch++) {
            if (!t->ch[ch].on || (!texchannel_def(ch)->socket && ch != TCH_NORMAL)) continue;
            char key[TL_IMAGE_PATH_LEN];
            texpaint_image_key(p, t, ch, key, sizeof key);
            jw_kstr(w, texchannel_def(ch)->id, key);
        }
        jw_obj_end(w);
        jw_obj_end(w);
    }
    jw_arr_end(w);
}

// --- texture_create -------------------------------------------------------------------------------------------------

// The mesh has a UV map with some area (all zeros: none was ever set).
static bool uv_has_area(const Mesh* m) {
    if (!m || !mesh_has_uv(m)) return false;
    for (uint32_t i = 0; i + 2 < m->rindex_count; i += 3) {
        const float *a = m->uv[m->rindices[i]], *b = m->uv[m->rindices[i + 1]], *d = m->uv[m->rindices[i + 2]];
        if (fabsf((b[0] - a[0]) * (d[1] - a[1]) - (d[0] - a[0]) * (b[1] - a[1])) > 1e-10f) return true;
    }
    return false;
}

static bool uv_leaves_square(const Mesh* m) {
    for (uint32_t i = 0; i < m->rindex_count; i++) {
        const float* a = m->uv[m->rindices[i]];
        if (a[0] < -1e-4f || a[0] > 1.0001f || a[1] < -1e-4f || a[1] > 1.0001f) return true;
    }
    return false;
}

#define WARN_MAX 8
#define WARN_LEN 240

static int t_texture_create(McpCall* c) {
    static const char* const keys[] = { "object", "resolution", "template", "channels", "base_color", "roughness", "metallic", "replace", NULL };
    if (!known_keys(c, "texture_create", keys)) return MCP_DONE;
    int obj, mesh;
    if (!mcp_need_mesh(c, "object", false, &obj, &mesh)) return MCP_DONE;
    Scene* s = c->host->scene;
    int res = PAINT_DEF_RES;
    const JsonValue* v = mcp_arg(c, "resolution");
    if (v) {
        res = v->type == JSON_NUMBER && v->num >= PAINT_MIN_RES && v->num <= MCP_TEX_MAX_RES && v->num == floor(v->num) ? (int)v->num : 0;
        if (!res || (res & (res - 1)))
            return mcp_fail(c, "\"resolution\" is a power of two from %d to %d (128 256 512 1024 2048 4096)", PAINT_MIN_RES, MCP_TEX_MAX_RES);
    }
    const TexTemplate* tpl = textemplate_get(0);
    v = mcp_arg(c, "template");
    if (v) {
        tpl = v->type == JSON_STRING ? textemplate_find(v->str) : NULL;
        if (!tpl || strcmp(tpl->id, v->str) != 0) {
            char list[480] = "";
            for (int i = 0; i < textemplate_count(); i++)
                snprintf(list + strlen(list), sizeof list - strlen(list), " %s", textemplate_get(i)->id);
            return mcp_fail(c, "\"template\" is one of:%s", list);
        }
    }
    uint32_t channels = tpl->channels;
    v = mcp_arg(c, "channels");
    if (v) {
        channels = 0;
        bool ok = v->type == JSON_ARRAY && v->count > 0;
        for (uint32_t i = 0; ok && i < v->count; i++) {
            int ch = v->items[i].type == JSON_STRING ? texchannel_find(v->items[i].str) : -1;
            ok = ch >= 0;
            if (ok) channels |= 1u << ch;
        }
        if (!ok) {
            char list[480];
            channel_list(NULL, list, sizeof list);
            return mcp_fail(c, "\"channels\" is the list of the channels the texture gets, from:%s", list);
        }
    }
    static const struct {
        const char* arg;
        int ch;
    } k_base[] = { { "base_color", TCH_BASE_COLOR }, { "roughness", TCH_ROUGHNESS }, { "metallic", TCH_METALLIC } };
    float base[3][3];
    bool has[3] = { false, false, false };
    for (int i = 0; i < 3; i++) {
        v = mcp_arg(c, k_base[i].arg);
        if (!v) continue;
        if (!(channels & (1u << k_base[i].ch)))
            return mcp_fail(c, "\"%s\" needs the \"%s\" channel: add it to \"channels\"", k_base[i].arg, texchannel_def(k_base[i].ch)->id);
        char what[40];
        snprintf(what, sizeof what, "\"%s\"", k_base[i].arg);
        if (!channel_value(c, v, k_base[i].ch, what, base[i])) return MCP_DONE;
        has[i] = true;
    }
    v = mcp_arg(c, "replace");
    if (v && v->type != JSON_TRUE && v->type != JSON_FALSE) return mcp_fail(c, "\"replace\" is true or false");
    Object* o = &s->objects[obj];
    if (texproject_of(s, o) && !mcp_arg_bool(c, "replace", false))
        return mcp_fail(c, "\"%s\" already has a texture: use texture_layer and paint on it, or pass \"replace\":true to start over (its paint is dropped)",
                        o->name);
    const Mesh* em = object_eval_mesh(s, o);
    if (!uv_has_area(em)) return mcp_fail(c, "\"%s\" has no UVs to paint on: call uv_unwrap first", o->name);
    int sets = o->slot_count > 0 ? o->slot_count : 1;
    if (sets > PAINT_MAX_SETS || (size_t)sets * (size_t)res * (size_t)res > PAINT_MAX_PROJECT_TEXELS)
        return mcp_fail(c, "\"%s\" has %d material slots: at resolution %d that is too much memory (at most %d slots and 4 x 4096 x 4096 "
                           "texels in all); use a lower \"resolution\" or fewer slots",
                        o->name, sets, res, PAINT_MAX_SETS);
    // what the binding changes that the AI may not expect
    char warnings[WARN_MAX][WARN_LEN];
    int nw = 0;
    for (int k = 0; k < o->slot_count; k++) {
        int mi = object_material(o, k);
        if (mi < 0) continue;
        bool shared = false;
        for (int i = 0; i < s->object_count && !shared; i++)
            for (int q = 0; i != obj && q < s->objects[i].slot_count && !shared; q++) shared = object_material(&s->objects[i], q) == mi;
        if (shared && nw < WARN_MAX)
            snprintf(warnings[nw++], WARN_LEN, "the material \"%s\" is also on other objects: they get the texture too", s->materials[mi].name);
        if (s->materials[mi].tree && nodetree_surface_principled(s->materials[mi].tree) < 0 && nw < WARN_MAX)
            snprintf(warnings[nw++], WARN_LEN, "the material \"%s\" had no Principled BSDF on its surface: its nodes were replaced",
                     s->materials[mi].name);
    }
    if (uv_leaves_square(em) && nw < WARN_MAX)
        snprintf(warnings[nw++], WARN_LEN, "some UVs of \"%s\" leave the 0..1 square: only that square is painted", o->name);
    if (!texpaint_data(s)) return mcp_fail(c, "out of memory");
    TexProject* p = texproject_create(s, obj, tpl->id, res, false);
    if (!p) return mcp_fail(c, "out of memory creating the texture");
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "texture_create %s", s->objects[obj].name);
    for (int i = 0; i < p->set_count; i++) {
        TexSet* t = &p->sets[i];
        for (int ch = 0; ch < TCH_COUNT; ch++) {
            bool want = (channels >> ch) & 1u;
            if (want && !t->ch[ch].on) texset_channel_add(t, ch, texchannel_def(ch)->format);
            else if (!want && t->ch[ch].on) texset_channel_remove(t, ch);
        }
        for (int k = 0; k < 3; k++)
            if (has[k] && t->layer_count && t->layers[0].content_count) {
                texsource_uniform(&t->layers[0].content[0].fill.src[k_base[k].ch], base[k][0], base[k][1], base[k][2]);
                texlayer_touch(&t->layers[0]);
            }
        texset_touch(t);
    }
    texpaint_bind_all(s, p); // the material's nodes follow the final channels
    texpaint_images_stale(s);
    if (!p->bound && nw < WARN_MAX)
        snprintf(warnings[nw++], WARN_LEN, "a material of \"%s\" could not be linked to the texture (out of memory)", s->objects[obj].name);
    mcp_scene_refresh(s);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_project(&w, s, &s->objects[obj], p);
    if (nw) {
        jw_key(&w, "warnings");
        jw_arr_begin(&w);
        for (int i = 0; i < nw; i++) jw_str(&w, warnings[i]);
        jw_arr_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- texture_layer --------------------------------------------------------------------------------------------------

typedef struct NewLayer {
    int type;
    const char* name;
    bool has_fill;
    TexFill fill;
    int blend; // -1: the layer's default
    float opacity;
} NewLayer;

static bool read_new_layer(McpCall* c, const TexSet* t, const JsonValue* a, NewLayer* n) {
    memset(n, 0, sizeof *n);
    n->blend = -1;
    n->opacity = 1.0f;
    if (a->type != JSON_OBJECT) {
        mcp_fail(c, "\"add\" is {type: paint or fill, name?, fill?, blend?, opacity?}");
        return false;
    }
    for (uint32_t i = 0; i < a->count; i++) {
        const char* k = a->members[i].key;
        if (strcmp(k, "type") && strcmp(k, "name") && strcmp(k, "fill") && strcmp(k, "blend") && strcmp(k, "opacity")) {
            mcp_fail(c, "\"add\" has no \"%s\"; it takes: type name fill blend opacity", k);
            return false;
        }
    }
    const char* type = json_get_str(a, "type", "");
    n->type = strcmp(type, "paint") == 0 ? TLT_PAINT : strcmp(type, "fill") == 0 ? TLT_FILL : -1;
    if (n->type < 0) {
        mcp_fail(c, "\"add\".type is paint or fill");
        return false;
    }
    n->name = json_get_str(a, "name", "");
    const JsonValue* fill = json_get(a, "fill");
    if (fill) {
        if (n->type != TLT_FILL || fill->type != JSON_OBJECT || !fill->count) {
            mcp_fail(c, "\"add\".fill is {channel: value} of a fill layer, e.g. {\"basecolor\":[1,0,0],\"roughness\":0.4}");
            return false;
        }
        texfill_default(&n->fill);
        for (int ch = 0; ch < TCH_COUNT; ch++) n->fill.src[ch].kind = TSRC_NONE; // only what is asked
        for (uint32_t i = 0; i < fill->count; i++) {
            int ch = need_channel(c, t, fill->members[i].key);
            if (ch < 0) return false;
            float val[3];
            char what[80];
            snprintf(what, sizeof what, "\"add\".fill.%.40s", fill->members[i].key);
            if (!channel_value(c, &fill->members[i].value, ch, what, val)) return false;
            texsource_uniform(&n->fill.src[ch], val[0], val[1], val[2]);
        }
        n->has_fill = true;
    }
    const JsonValue* b = json_get(a, "blend");
    if (b) {
        n->blend = b->type == JSON_STRING ? texblend_find(b->str) : -1;
        if (n->blend < 0 || n->blend == TBM_PASSTHROUGH) {
            mcp_fail(c, "\"add\".blend is a blending mode: normal multiply screen overlay linear_dodge subtract darken lighten replace color value ...");
            return false;
        }
    }
    const JsonValue* op = json_get(a, "opacity");
    if (op) {
        if (op->type != JSON_NUMBER || !(op->num >= 0 && op->num <= 1)) {
            mcp_fail(c, "\"add\".opacity is a number from 0 to 1");
            return false;
        }
        n->opacity = (float)op->num;
    }
    return true;
}

static int t_texture_layer(McpCall* c) {
    static const char* const keys[] = { "object", "set", "add", "active", "visible", "remove", NULL };
    if (!known_keys(c, "texture_layer", keys)) return MCP_DONE;
    int obj;
    TexProject* p;
    TexSet* t;
    if (!need_set(c, &obj, &p, &t)) return MCP_DONE;
    Scene* s = c->host->scene;
    const JsonValue* add = mcp_arg(c, "add");
    const JsonValue* act = mcp_arg(c, "active");
    const JsonValue* vis = mcp_arg(c, "visible");
    const JsonValue* rem = mcp_arg(c, "remove");
    if (!add && !act && !vis && !rem) return mcp_fail(c, "texture_layer needs add, active, visible or remove");
    // everything is checked (and the layers named by their uid, since adding moves the indices) before any change
    NewLayer n;
    if (add) {
        if (t->layer_count >= PAINT_MAX_LAYERS) return mcp_fail(c, "the set has %d layers, the most: remove one first", t->layer_count);
        if (!read_new_layer(c, t, add, &n)) return MCP_DONE;
    }
    uint32_t act_uid = 0, rem_uid = 0, vis_uid[PAINT_MAX_LAYERS];
    bool vis_on[PAINT_MAX_LAYERS];
    uint32_t nvis = 0;
    if (act) {
        int i = need_layer(c, t, act);
        if (i < 0) return MCP_DONE;
        act_uid = t->layers[i].uid;
    }
    if (vis) {
        if (vis->type != JSON_OBJECT || !vis->count || vis->count > PAINT_MAX_LAYERS)
            return mcp_fail(c, "\"visible\" is {layer name: true or false}");
        for (uint32_t k = 0; k < vis->count; k++) {
            JsonValue name;
            memset(&name, 0, sizeof name);
            name.type = JSON_STRING;
            name.str = vis->members[k].key;
            int i = need_layer(c, t, &name);
            if (i < 0) return MCP_DONE;
            const JsonValue* on = &vis->members[k].value;
            if (on->type != JSON_TRUE && on->type != JSON_FALSE) return mcp_fail(c, "\"visible\" is {layer name: true or false}");
            vis_uid[nvis] = t->layers[i].uid;
            vis_on[nvis++] = on->type == JSON_TRUE;
        }
    }
    if (rem) {
        int i = need_layer(c, t, rem);
        if (i < 0) return MCP_DONE;
        rem_uid = t->layers[i].uid;
    }
    TexPaintData* d = texpaint_data(s);
    bool changed = false;
    if (add) {
        int i = n.type == TLT_FILL ? texset_add_fill(d, t, n.has_fill ? &n.fill : NULL, n.name) : texset_add_layer(d, t, TLT_PAINT, n.name);
        if (i < 0) return mcp_fail(c, "out of memory adding the layer");
        if (n.blend >= 0) texlayer_set_blend(&t->layers[i], -1, n.blend);
        if (n.opacity < 1.0f) texlayer_set_opacity(&t->layers[i], -1, n.opacity);
        changed = true;
    }
    if (act) {
        int i = texset_find_layer(t, act_uid);
        if (i >= 0 && i != t->active) {
            t->active = i;
            t->active_mask = false;
            t->active_effect = -1;
            changed = true;
        }
    }
    for (uint32_t k = 0; k < nvis; k++) {
        int i = texset_find_layer(t, vis_uid[k]);
        if (i >= 0 && t->layers[i].visible != vis_on[k]) {
            t->layers[i].visible = vis_on[k];
            texlayer_touch(&t->layers[i]);
            changed = true;
        }
    }
    if (rem) {
        int i = texset_find_layer(t, rem_uid);
        if (i >= 0) {
            texset_delete_layer(t, i);
            changed = true;
        }
    }
    if (changed) {
        texset_touch(t);
        texpaint_images_stale(s);
        c->changed = true;
        snprintf(c->undo_label, sizeof c->undo_label, "texture_layer %s", s->objects[obj].name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "set", t->name);
    jw_layers(&w, t);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- get_texture ----------------------------------------------------------------------------------------------------

static void jw_four(JsonWriter* w, const char* key, const float v[4]) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (int k = 0; k < 4; k++) mcp_jw_num(w, v[k]);
    jw_arr_end(w);
}

static int t_get_texture(McpCall* c) {
    static const char* const keys[] = { "object", "set", "channel", "max_size", NULL };
    if (!known_keys(c, "get_texture", keys)) return MCP_DONE;
    int obj;
    TexProject* p;
    TexSet* t;
    if (!need_set(c, &obj, &p, &t)) return MCP_DONE;
    Scene* s = c->host->scene;
    const JsonValue* v = mcp_arg(c, "channel");
    if (v && v->type != JSON_STRING) return mcp_fail(c, "\"channel\" is a channel's name, e.g. basecolor");
    int ch = need_channel(c, t, v ? v->str : "basecolor");
    if (ch < 0) return MCP_DONE;
    int max = 512;
    v = mcp_arg(c, "max_size");
    if (v) {
        if (v->type != JSON_NUMBER || !(v->num >= 32 && v->num <= MCP_TEX_PREVIEW_MAX))
            return mcp_fail(c, "\"max_size\" is from 32 to %d pixels", MCP_TEX_PREVIEW_MAX);
        max = (int)v->num;
    }
    int w0 = 0, h0 = 0;
    uint8_t* rgba = texcomp_channel_rgba8(s, p, t, ch, 0, &w0, &h0);
    if (!rgba) return mcp_fail(c, "out of memory composing the texture");
    const Mesh* m = texcomp_mesh(s, p, NULL);
    TexPosMap* pm = m ? texposmap_build(m, t->slot, w0, h0, t->tiles, 1, 0) : NULL;
    McpTexStats st;
    mcp_tex_stats(rgba, w0, h0, pm, &st);
    texposmap_free(pm);
    int ow = 0, oh = 0;
    bool ok = mcp_png(c, rgba, w0, h0, max, &ow, &oh);
    free(rgba);
    if (!ok) return mcp_fail(c, "the picture could not be encoded");
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "set", t->name);
    jw_kstr(&w, "channel", texchannel_def(ch)->id);
    jw_key(&w, "size");
    jw_arr_begin(&w);
    jw_int(&w, t->width);
    jw_int(&w, t->height);
    jw_arr_end(&w);
    jw_key(&w, "picture");
    jw_arr_begin(&w);
    jw_int(&w, ow);
    jw_int(&w, oh);
    jw_arr_end(&w);
    jw_four(&w, "mean", st.mean);
    jw_four(&w, "min", st.min);
    jw_four(&w, "max", st.max);
    jw_key(&w, "covered");
    mcp_jw_num(&w, st.covered);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- paint ----------------------------------------------------------------------------------------------------------

#define PAINT_MAX_WORK 2000000000.0        // texels x dabs tested in one call
#define PAINT_MAX_SNAP 400000000.0         // points x triangles of the nearest point search
#define PAINT_MAX_BYTES ((size_t)1 << 30)  // painted texels of the whole scene
#define PAINT_MAX_COORD 1000000.0

// "values": {channel: value}; a mask takes {"mask": 0..1}.
static bool read_values(McpCall* c, const TexSet* t, bool mask, McpPaintValues* out) {
    memset(out, 0, sizeof *out);
    const JsonValue* v = mcp_arg(c, "values");
    if (mask) {
        const JsonValue* g = v && v->type == JSON_OBJECT && v->count == 1 ? json_get(v, "mask") : NULL;
        if (!g || g->type != JSON_NUMBER || !(g->num >= 0 && g->num <= 1)) {
            mcp_fail(c, "painting a mask, \"values\" is {\"mask\": 0 to 1} (1 shows the layer, 0 hides it)");
            return false;
        }
        out->ch_mask = 1;
        out->v[0][0] = (float)g->num;
        return true;
    }
    if (!v || v->type != JSON_OBJECT || !v->count) {
        mcp_fail(c, "\"values\" is {channel: value}, e.g. {\"basecolor\":[1,0,0],\"roughness\":0.4}");
        return false;
    }
    for (uint32_t i = 0; i < v->count; i++) {
        int ch = need_channel(c, t, v->members[i].key);
        if (ch < 0) return false;
        char what[80];
        snprintf(what, sizeof what, "values.%.40s", v->members[i].key);
        if (!channel_value(c, &v->members[i].value, ch, what, out->v[ch])) return false;
        out->ch_mask |= 1u << ch;
    }
    return true;
}

static bool arg_factor(McpCall* c, const char* name, float def, float* out) {
    const JsonValue* v = mcp_arg(c, name);
    *out = def;
    if (!v) return true;
    if (v->type != JSON_NUMBER || !(v->num >= 0 && v->num <= 1)) {
        mcp_fail(c, "\"%s\" is a number from 0 to 1", name);
        return false;
    }
    *out = (float)v->num;
    return true;
}

typedef struct SnapJob {
    const Mesh* m;
    const vec3* in;
    vec3 *out, *nrm;
    float* dist;
} SnapJob;

// A point onto the mesh's nearest surface point, with the normal of its face.
static void snap_point(void* arg, int i) {
    SnapJob* j = arg;
    uint32_t tri = 0;
    float b[2];
    j->dist[i] = -1.0f;
    if (!hair_closest_on_mesh(j->m, j->in[i], &tri, b)) return;
    j->out[i] = texgeom_tri_point(j->m, tri, b[0], b[1]);
    j->nrm[i] = texgeom_tri_face_normal(j->m, tri);
    j->dist[i] = v3_len(v3_sub(j->out[i], j->in[i]));
}

// What the call would test (texels x dabs) and the blocks it may write, before anything is changed.
static void paint_cost(const TexSet* t, const TexPosMap* pm, const float* uv, const vec3* pts, uint32_t n, float r, double* work,
                       size_t* blocks) {
    int bw = (t->width + TEX_BLOCK - 1) / TEX_BLOCK, bh = (t->height + TEX_BLOCK - 1) / TEX_BLOCK;
    *work = 0;
    *blocks = 0;
    if (uv) {
        uint8_t used[(MCP_TEX_MAX_RES / TEX_BLOCK) * (MCP_TEX_MAX_RES / TEX_BLOCK) * 4]; // sets of the app up to 8192
        memset(used, 0, sizeof used);
        for (uint32_t d = 0; d < n; d++) {
            int x0 = (int)floorf((uv[2 * d] - r) * t->width / TEX_BLOCK), x1 = (int)floorf((uv[2 * d] + r) * t->width / TEX_BLOCK);
            int y0 = (int)floorf((uv[2 * d + 1] - r) * t->height / TEX_BLOCK), y1 = (int)floorf((uv[2 * d + 1] + r) * t->height / TEX_BLOCK);
            if (x0 < 0) x0 = 0;
            if (y0 < 0) y0 = 0;
            if (x1 >= bw) x1 = bw - 1;
            if (y1 >= bh) y1 = bh - 1;
            for (int y = y0; y <= y1; y++)
                for (int x = x0; x <= x1; x++) {
                    size_t at = (size_t)y * bw + x;
                    *work += TEX_BLOCK_TEXELS;
                    if (at < sizeof used && !used[at]) used[at] = 1, (*blocks)++;
                }
        }
        return;
    }
    for (int cell = 0; cell < pm->bw * pm->bh * pm->tiles; cell++) {
        const TexPosBlock* pb = pm->blocks[cell];
        if (!pb) continue;
        uint32_t hits = 0;
        for (uint32_t d = 0; d < n; d++) {
            const float p[3] = { pts[d].x, pts[d].y, pts[d].z };
            float d2 = 0;
            for (int k = 0; k < 3; k++) {
                float o = p[k] < pb->bmin[k] ? pb->bmin[k] - p[k] : p[k] > pb->bmax[k] ? p[k] - pb->bmax[k] : 0.0f;
                d2 += o * o;
            }
            hits += d2 <= r * r;
        }
        *work += (double)hits * pb->covered;
        *blocks += hits > 0;
    }
}

static size_t painted_bytes(const Scene* s) {
    size_t total = 0;
    for (int i = 0; s->tex && i < s->tex->count; i++)
        for (int k = 0; k < s->tex->projects[i].set_count; k++) {
            size_t b = 0;
            texset_stats(&s->tex->projects[i].sets[k], NULL, NULL, &b);
            total += b;
        }
    return total;
}

// "layer" (default the active one) to paint on, its mask or its content; -1 after mcp_fail.
static int need_paint_layer(McpCall* c, const TexSet* t, bool mask) {
    int layer = t->active >= 0 && t->active < t->layer_count ? t->active : 0;
    const JsonValue* v = mcp_arg(c, "layer");
    if (v && (layer = need_layer(c, t, v)) < 0) return -1;
    if (!t->layer_count) {
        mcp_fail(c, "the set has no layer: call texture_layer add first");
        return -1;
    }
    int type = t->layers[layer].type;
    if (!mask && (type == TLT_FOLDER || type == TLT_INSTANCE)) {
        mcp_fail(c, "\"%s\" is a %s: paint goes into a paint or fill layer (\"layer\", or texture_layer add)", t->layers[layer].name,
                 k_layer_types[type]);
        return -1;
    }
    return layer;
}

// The painted texels still fit in memory after writing `blocks` blocks of the channels; false after mcp_fail.
static bool paint_memory_fits(McpCall* c, const TexSet* t, const McpPaintValues* values, bool mask, size_t blocks) {
    size_t grow = 0;
    for (int ch = 0; ch < TCH_COUNT; ch++)
        if (mask ? ch == 0 : (values->ch_mask >> ch) & 1u)
            grow += blocks * texfmt_block_words(mask ? TPF_R8 : texformat_plane(t->ch[ch].format)) * 4;
    if (painted_bytes(c->host->scene) + grow <= PAINT_MAX_BYTES) return true;
    mcp_fail(c, "the painted textures would take more than 1 GiB of memory: use a lower resolution (texture_create replace) or "
                "remove layers (texture_layer remove)");
    return false;
}

// The layer gets what the paint goes into (a mask when asked, its paint effect). False without memory.
static bool paint_prepare_layer(TexPaintData* d, TexSet* t, TexLayer* l, bool mask) {
    if (mask && !l->has_mask) texlayer_add_mask(d, l, 0);
    bool has_paint = false;
    for (int i = 0; i < (mask ? l->mask_count : l->content_count); i++) has_paint |= (mask ? l->mask : l->content)[i].type == TFX_PAINT;
    bool ready = has_paint || texlayer_add_effect(d, l, mask, TFX_PAINT) != NULL;
    if (ready && mask && l->mask_bg) { // a white mask's new plane starts white, not the plane's black
        bool fresh = true;
        for (int i = 0; i < l->mask_count; i++) fresh &= !l->mask[i].paint[0];
        TexPlane* pl = texlayer_paint_plane(l, t, true, -1, 0);
        if (pl && fresh) {
            const float white[4] = { 1, 1, 1, 0 };
            texplane_set_default(pl, white);
        }
    }
    return ready;
}

// After a paint or a decal (ran: what it returned). Nothing painted: the layer exactly as before (*keep moves back into
// it, *kept false) and no undo step; ran != 0 also fails the call and returns false.
static bool paint_commit(McpCall* c, const char* tool, int obj, TexSet* t, TexLayer* l, TexLayer* keep, bool* kept, int ran,
                         const McpPaintReport* rep) {
    if (ran || !rep->texels) {
        texlayer_free(l);
        *l = *keep;
        *kept = false;
        if (ran) mcp_fail(c, "out of memory painting: nothing was changed");
        return !ran;
    }
    texlayer_touch(l);
    texset_touch(t);
    texpaint_images_stale(c->host->scene);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "%s %s", tool, c->host->scene->objects[obj].name);
    return true;
}

// {object, set, layer, texels, blocks, missed} and the members the caller adds before jw_warning.
static void jw_paint_report(JsonWriter* w, const char* object, const TexSet* t, const TexLayer* l, const McpPaintReport* rep) {
    jw_kstr(w, "object", object);
    jw_kstr(w, "set", t->name);
    jw_kstr(w, "layer", l->name);
    jw_key(w, "texels");
    jw_int(w, rep->texels);
    jw_key(w, "blocks");
    jw_int(w, rep->blocks);
    jw_key(w, "missed");
    jw_int(w, rep->missed);
}

static void jw_warnings(JsonWriter* w, const char* warning, const char* other) {
    if (!warning[0] && !other[0]) return;
    jw_key(w, "warnings");
    jw_arr_begin(w);
    if (warning[0]) jw_str(w, warning);
    if (other[0]) jw_str(w, other);
    jw_arr_end(w);
}

static int t_paint(McpCall* c) {
    static const char* const keys[] = { "object", "set", "layer", "mode", "points", "radius", "hardness", "opacity", "backface", "values",
                                        "mask", "space", NULL };
    if (!known_keys(c, "paint", keys)) return MCP_DONE;
    int obj;
    TexProject* p;
    TexSet* t;
    if (!need_set(c, &obj, &p, &t)) return MCP_DONE;
    Scene* s = c->host->scene;
    const char* mode = mcp_arg_str(c, "mode", "");
    bool surface = strcmp(mode, "surface") == 0;
    if (!surface && strcmp(mode, "uv") != 0) return mcp_fail(c, "\"mode\" is uv or surface (points on the mesh in 3D)");
    const JsonValue* v = mcp_arg(c, "mask");
    if (v && v->type != JSON_TRUE && v->type != JSON_FALSE) return mcp_fail(c, "\"mask\" is true or false");
    bool mask = mcp_arg_bool(c, "mask", false);
    int layer = need_paint_layer(c, t, mask);
    if (layer < 0) return MCP_DONE;
    McpPaintValues values;
    if (!read_values(c, t, mask, &values)) return MCP_DONE;
    McpPaintBrush brush;
    if (!arg_factor(c, "hardness", 0.5f, &brush.hardness) || !arg_factor(c, "opacity", 1.0f, &brush.opacity)) return MCP_DONE;
    v = mcp_arg(c, "backface");
    if (v && v->type != JSON_TRUE && v->type != JSON_FALSE) return mcp_fail(c, "\"backface\" is true or false");
    brush.backface = mcp_arg_bool(c, "backface", false);
    v = mcp_arg(c, "radius");
    double max_radius = surface ? PAINT_MAX_COORD : 2.0;
    if (!v || v->type != JSON_NUMBER || !(v->num > 1e-6 && v->num <= max_radius))
        return mcp_fail(c, "\"radius\" is required: above 0, up to %g (%s)", max_radius,
                        surface ? "meters, or mesh units with space local" : "UV units, the square is 1 wide");
    brush.radius = (float)v->num;
    const char* space = mcp_arg_str(c, "space", "world");
    bool world = strcmp(space, "world") == 0;
    if (!world && strcmp(space, "local") != 0) return mcp_fail(c, "\"space\": \"world\" (default) or \"local\" (the mesh's own coordinates)");
    if (!surface && mcp_arg(c, "space")) return mcp_fail(c, "\"space\" belongs to mode surface");
    int per = surface ? 3 : 2;
    const JsonValue* pv = mcp_arg(c, "points");
    if (!pv || pv->type != JSON_ARRAY || !pv->count || pv->count % per)
        return mcp_fail(c, "\"points\" is a flat list of %d numbers per dab (%s)", per, surface ? "x,y,z, ..." : "u,v, ...");
    if (pv->count / per > MCP_PAINT_MAX_POINTS) return mcp_fail(c, "\"points\" has %u dabs: at most %u in one call", pv->count / per, MCP_PAINT_MAX_POINTS);
    uint32_t n = pv->count / per;
    for (uint32_t i = 0; i < pv->count; i++) {
        const JsonValue* x = &pv->items[i];
        double lo = surface ? -PAINT_MAX_COORD : 0.0, hi = surface ? PAINT_MAX_COORD : 1.0;
        if (x->type != JSON_NUMBER || !(x->num >= lo && x->num <= hi))
            return mcp_fail(c, "points[%u] is not a number from %g to %g", i, lo, hi);
    }
    if (!surface && t->udim) return mcp_fail(c, "this set uses UDIM tiles: paint it with mode surface");

    int result = MCP_DONE;
    float* uv = NULL;
    vec3 *raw = NULL, *pts = NULL, *nrm = NULL;
    float* dist = NULL;
    TexPosMap* pm = NULL;
    TexLayer keep;
    memset(&keep, 0, sizeof keep);
    bool kept = false;
    char warning[240] = "";
    const Mesh* m = texcomp_mesh(s, p, NULL);
    if (!m) {
        mcp_fail(c, "\"%s\" has no UVs to paint on: call uv_unwrap first", p->object);
        goto done;
    }
    if (!surface) {
        uv = malloc(sizeof *uv * pv->count);
        if (!uv) {
            mcp_fail(c, "out of memory");
            goto done;
        }
        for (uint32_t i = 0; i < pv->count; i++) uv[i] = (float)pv->items[i].num;
    } else {
        raw = malloc(sizeof *raw * n);
        pts = malloc(sizeof *pts * n);
        nrm = malloc(sizeof *nrm * n);
        dist = malloc(sizeof *dist * n);
        if (!raw || !pts || !nrm || !dist) {
            mcp_fail(c, "out of memory");
            goto done;
        }
        for (uint32_t i = 0; i < n; i++)
            raw[i] = v3((float)pv->items[3 * i].num, (float)pv->items[3 * i + 1].num, (float)pv->items[3 * i + 2].num);
        float scale = 1.0f;
        if (world) {
            scene_update_world(s);
            mat4 xf = object_matrix(&s->objects[obj]), inv;
            if (!mat4_inverse(xf, &inv)) {
                mcp_fail(c, "\"%s\" has a scale of zero: paint with space local", s->objects[obj].name);
                goto done;
            }
            float lx = v3_len(mat4_mul_dir(xf, v3(1, 0, 0))), ly = v3_len(mat4_mul_dir(xf, v3(0, 1, 0))),
                  lz = v3_len(mat4_mul_dir(xf, v3(0, 0, 1)));
            scale = cbrtf(lx * ly * lz);
            float low = fminf(lx, fminf(ly, lz)), high = fmaxf(lx, fmaxf(ly, lz));
            if (high > low * 1.01f)
                snprintf(warning, sizeof warning, "the object's scale is not the same on every axis: the radius was taken by the mean scale");
            for (uint32_t i = 0; i < n; i++) raw[i] = mat4_mul_point(inv, raw[i]);
        }
        float asked = brush.radius;
        brush.radius = asked / scale;
        if ((double)n * m->tri_count > PAINT_MAX_SNAP) {
            mcp_fail(c, "too much for one call: %u dabs on a mesh of %u triangles; send fewer points per call (up to %u)", n, m->tri_count,
                     (uint32_t)(PAINT_MAX_SNAP / m->tri_count));
            goto done;
        }
        SnapJob job = { m, raw, pts, nrm, dist };
        tl_parallel_for((int)n, snap_point, &job);
        for (uint32_t i = 0; i < n; i++)
            if (dist[i] < 0.0f || dist[i] > 2.0f * brush.radius) {
                mcp_fail(c, "points[%u..%u] is %g from the surface, more than 2 x radius (%g): take points on the mesh (raycast, "
                            "get_mesh; \"space\" says whose coordinates they are) or a larger radius",
                         3 * i, 3 * i + 2, (double)dist[i] * scale, 2.0 * asked);
                goto done;
            }
        pm = texposmap_build(m, t->slot, t->width, t->height, t->tiles, t->tile_count, 2);
        if (!pm) {
            mcp_fail(c, "out of memory mapping the mesh to the texture");
            goto done;
        }
    }
    double work = 0;
    size_t blocks = 0;
    paint_cost(t, pm, uv, pts, n, brush.radius, &work, &blocks);
    if (work > PAINT_MAX_WORK) {
        mcp_fail(c, "too much for one call (%u dabs of this radius over a %d texture): use fewer points, a smaller radius or split the call",
                 n, t->width);
        goto done;
    }
    if (!paint_memory_fits(c, t, &values, mask, blocks)) goto done;

    // the layer as it was, to put it back if nothing gets painted (texels shared, copy on write)
    TexLayer* l = &t->layers[layer];
    if (!texlayer_copy(&keep, l)) {
        mcp_fail(c, "out of memory");
        goto done;
    }
    kept = true;
    bool ready = paint_prepare_layer(texpaint_data(s), t, l, mask);
    McpPaintReport rep;
    memset(&rep, 0, sizeof rep);
    int ran = !ready ? -1
              : surface ? mcp_paint_surface(t, l, mask, pm, pts, nrm, n, &brush, &values, &rep)
                        : mcp_paint_uv(t, l, mask, uv, n, &brush, &values, &rep);
    if (!paint_commit(c, "paint", obj, t, l, &keep, &kept, ran, &rep)) goto done;
    if (!rep.texels) {
        rep.missed = n;
        snprintf(warning, sizeof warning, "no texel was reached: nothing was painted (points off this set's faces, a radius smaller than a "
                                          "texel, opacity 0 or faces turned away: see backface)");
    } else if (!l->visible) {
        snprintf(warning, sizeof warning, "the layer \"%s\" is hidden: texture_layer visible shows it", l->name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_paint_report(&w, s->objects[obj].name, t, l, &rep);
    jw_warnings(&w, warning, "");
    jw_obj_end(&w);
    mcp_put_json(c, &w);
done:
    if (kept) texlayer_free(&keep);
    texposmap_free(pm);
    free(uv);
    free(raw);
    free(pts);
    free(nrm);
    free(dist);
    return result;
}

// --- decal ----------------------------------------------------------------------------------------------------------

#define DECAL_MIN_TEXT_PX 8
#define DECAL_MAX_PAD 256

// [x,y,z] of a point or a direction: 1 read, 0 absent, -1 after mcp_fail.
static int arg_point(McpCall* c, const char* name, vec3* out) {
    const JsonValue* v = mcp_arg(c, name);
    if (!v) return 0;
    bool ok = v->type == JSON_ARRAY && v->count == 3;
    for (int k = 0; ok && k < 3; k++)
        ok = v->items[k].type == JSON_NUMBER && v->items[k].num >= -PAINT_MAX_COORD && v->items[k].num <= PAINT_MAX_COORD;
    if (!ok) {
        mcp_fail(c, "\"%s\" is [x,y,z]", name);
        return -1;
    }
    *out = v3((float)v->items[0].num, (float)v->items[1].num, (float)v->items[2].num);
    return 1;
}

// A size of the decal's box: 1 read, 0 absent, -1 after mcp_fail.
static int arg_size(McpCall* c, const char* name, float* out) {
    const JsonValue* v = mcp_arg(c, name);
    *out = 0.0f;
    if (!v) return 0;
    if (v->type != JSON_NUMBER || !(v->num > 1e-6 && v->num <= PAINT_MAX_COORD)) {
        mcp_fail(c, "\"%s\" is a size above 0 (meters, or mesh units with space local)", name);
        return -1;
    }
    *out = (float)v->num;
    return 1;
}

static bool text_color(const JsonValue* v, float out[4]) { // [r,g,b] or [r,g,b,a]
    bool ok = v && v->type == JSON_ARRAY && (v->count == 3 || v->count == 4);
    out[3] = 1.0f;
    for (uint32_t k = 0; ok && k < v->count; k++) {
        ok = v->items[k].type == JSON_NUMBER && v->items[k].num >= 0.0 && v->items[k].num <= 1.0;
        if (ok) out[k] = (float)v->items[k].num;
    }
    return ok;
}

// "text": the inscription rasterized into *out; false after mcp_fail.
static bool arg_text(McpCall* c, McpRaster* out) {
    const JsonValue* a = mcp_arg(c, "text");
    static const char* const form = "\"text\" is {string, height_px, color, background?, pad?}";
    if (a->type != JSON_OBJECT) {
        mcp_fail(c, "%s", form);
        return false;
    }
    for (uint32_t i = 0; i < a->count; i++) {
        const char* k = a->members[i].key;
        if (strcmp(k, "string") && strcmp(k, "height_px") && strcmp(k, "color") && strcmp(k, "background") && strcmp(k, "pad")) {
            mcp_fail(c, "\"text\" has no \"%.40s\" (the font is the system's); %s", k, form);
            return false;
        }
    }
    const JsonValue* str = json_get(a, "string");
    if (!str || str->type != JSON_STRING || !str->str[0] || strlen(str->str) > MCP_TEXT_MAX_BYTES) {
        mcp_fail(c, "\"text\".string is the inscription, 1 to %d bytes of UTF-8 (\\n starts a line)", MCP_TEXT_MAX_BYTES);
        return false;
    }
    const JsonValue* hv = json_get(a, "height_px");
    if (!hv || hv->type != JSON_NUMBER || !(hv->num >= DECAL_MIN_TEXT_PX && hv->num <= MCP_TEXT_MAX_HEIGHT) || hv->num != floor(hv->num)) {
        mcp_fail(c, "\"text\".height_px is the pixels of one line, %d to %d (128 is a good start)", DECAL_MIN_TEXT_PX, MCP_TEXT_MAX_HEIGHT);
        return false;
    }
    float color[4], bg[4] = { 0, 0, 0, 0 };
    if (!text_color(json_get(a, "color"), color)) {
        mcp_fail(c, "\"text\".color is [r,g,b] or [r,g,b,a], each 0 to 1 (sRGB)");
        return false;
    }
    const JsonValue* bv = json_get(a, "background");
    if (bv && !text_color(bv, bg)) {
        mcp_fail(c, "\"text\".background is [r,g,b] or [r,g,b,a], each 0 to 1 (sRGB); without it the background is clear");
        return false;
    }
    int height = (int)hv->num, pad = bv ? height / 8 : 0;
    const JsonValue* pv = json_get(a, "pad");
    if (pv) {
        if (pv->type != JSON_NUMBER || !(pv->num >= 0 && pv->num <= DECAL_MAX_PAD) || pv->num != floor(pv->num)) {
            mcp_fail(c, "\"text\".pad is 0 to %d pixels around the inscription", DECAL_MAX_PAD);
            return false;
        }
        pad = (int)pv->num;
    }
    char err[240] = "";
    if (!mcp_text_raster(str->str, height, color, bg, pad, out, err, sizeof err)) {
        mcp_fail(c, "%s", err);
        return false;
    }
    return true;
}

static int t_decal(McpCall* c) {
    static const char* const keys[] = { "object", "set",    "layer", "png_base64", "text",    "center", "normal", "up",
                                        "width",  "height", "depth", "opacity",    "values",  "space",  NULL };
    if (!known_keys(c, "decal", keys)) return MCP_DONE;
    int obj;
    TexProject* p;
    TexSet* t;
    if (!need_set(c, &obj, &p, &t)) return MCP_DONE;
    Scene* s = c->host->scene;
    int layer = need_paint_layer(c, t, false);
    if (layer < 0) return MCP_DONE;
    bool has_png = mcp_arg(c, "png_base64") != NULL, has_text = mcp_arg(c, "text") != NULL;
    if (has_png == has_text) return mcp_fail(c, "decal takes one picture: png_base64 or text, not both and not neither");
    vec3 center, normal = v3(0, 0, 0), up = v3(0, 0, 0);
    int has_center = arg_point(c, "center", &center);
    if (!has_center) return mcp_fail(c, "\"center\" [x,y,z] is required: a point on the surface (raycast, get_mesh)");
    if (has_center < 0) return MCP_DONE;
    int has_normal = arg_point(c, "normal", &normal);
    if (has_normal < 0) return MCP_DONE;
    if (has_normal && !(v3_len(normal) > 1e-6f)) return mcp_fail(c, "\"normal\" is the direction out of the surface, not [0,0,0]");
    int has_up = arg_point(c, "up", &up);
    if (has_up < 0) return MCP_DONE;
    if (has_up && !(v3_len(up) > 1e-6f)) return mcp_fail(c, "\"up\" is where the picture's top points, not [0,0,0]");
    float width, height, depth, opacity;
    int has_w = arg_size(c, "width", &width), has_h = has_w < 0 ? -1 : arg_size(c, "height", &height);
    if (has_h < 0) return MCP_DONE;
    if (!has_w && !has_h) return mcp_fail(c, "decal needs \"width\" or \"height\" (with one, the other follows the picture's shape)");
    int has_depth = arg_size(c, "depth", &depth);
    if (has_depth < 0 || !arg_factor(c, "opacity", 1.0f, &opacity)) return MCP_DONE;
    const char* space = mcp_arg_str(c, "space", "world");
    bool world = strcmp(space, "world") == 0;
    if (!world && strcmp(space, "local") != 0) return mcp_fail(c, "\"space\": \"world\" (default) or \"local\" (the mesh's own coordinates)");
    // the image gives the base color; "values" gives what the other channels take under it
    McpPaintValues values;
    memset(&values, 0, sizeof values);
    if (mcp_arg(c, "values")) {
        if (!read_values(c, t, false, &values)) return MCP_DONE;
        if ((values.ch_mask >> TCH_BASE_COLOR) & 1u)
            return mcp_fail(c, "values has no basecolor in a decal: the image's colors are the base color (a text: text.color)");
    }
    if (t->ch[TCH_BASE_COLOR].on) values.ch_mask |= 1u << TCH_BASE_COLOR;
    if (!values.ch_mask)
        return mcp_fail(c, "the set has no basecolor channel: say in \"values\" what the decal's shape paints, e.g. {\"roughness\":0.2}");
    McpRaster img;
    if (has_png ? !mcp_arg_png(c, "png_base64", &img) : !arg_text(c, &img)) return MCP_DONE;
    if (!has_w) width = height * img.w / img.h;
    if (!has_h) height = width * img.h / img.w;
    if (!has_depth) depth = 0.25f * fminf(width, height);

    TexPosMap* pm = NULL;
    TexLayer keep;
    memset(&keep, 0, sizeof keep);
    bool kept = false;
    char warning[240] = "", hidden[240] = "";
    const Mesh* m = texcomp_mesh(s, p, NULL);
    if (!m) {
        mcp_fail(c, "\"%s\" has no UVs to paint on: call uv_unwrap first", p->object);
        goto done;
    }
    McpDecal d;
    memset(&d, 0, sizeof d);
    d.img = &img;
    d.center = center;
    d.min_facing = 0.2f;
    vec3 n = normal, top = up;
    float scale = 1.0f;
    if (world) { // to the mesh's space, with the object's mean scale for the sizes
        scene_update_world(s);
        mat4 xf = object_matrix(&s->objects[obj]), inv;
        if (!mat4_inverse(xf, &inv)) {
            mcp_fail(c, "\"%s\" has a scale of zero: use space local", s->objects[obj].name);
            goto done;
        }
        vec3 ax = mat4_mul_dir(xf, v3(1, 0, 0)), ay = mat4_mul_dir(xf, v3(0, 1, 0)), az = mat4_mul_dir(xf, v3(0, 0, 1));
        float lx = v3_len(ax), ly = v3_len(ay), lz = v3_len(az);
        scale = cbrtf(lx * ly * lz);
        float low = fminf(lx, fminf(ly, lz)), high = fmaxf(lx, fmaxf(ly, lz));
        if (high > low * 1.01f)
            snprintf(warning, sizeof warning, "the object's scale is not the same on every axis: the decal's size was taken by the mean "
                                              "scale and may look stretched");
        d.mirror_x = v3_dot(v3_cross(ax, ay), az) < 0.0f; // a mirrored object: the picture still reads from outside
        d.center = mat4_mul_point(inv, center);
        if (has_normal) n = v3(v3_dot(ax, normal), v3_dot(ay, normal), v3_dot(az, normal)); // normals by the transpose
        if (has_up) top = mat4_mul_dir(inv, up);
    }
    d.width = width / scale;
    d.height = height / scale;
    d.depth = depth / scale;
    if (!has_normal) { // the surface's normal at the center
        uint32_t tri = 0;
        float bary[2];
        if (!hair_closest_on_mesh(m, d.center, &tri, bary)) {
            mcp_fail(c, "the mesh has no surface to take the normal from: give \"normal\"");
            goto done;
        }
        float away = v3_len(v3_sub(texgeom_tri_point(m, tri, bary[0], bary[1]), d.center));
        if (away > d.depth) {
            mcp_fail(c, "\"center\" is %g from the surface, more than depth (%g): take a point on the mesh (raycast; \"space\" says "
                        "whose coordinates it is), or give \"normal\" and a larger \"depth\"",
                     (double)away * scale, (double)depth);
            goto done;
        }
        n = texgeom_tri_face_normal(m, tri);
    }
    if (!(v3_len(n) > 1e-12f)) {
        mcp_fail(c, "the surface has no normal at \"center\": give \"normal\"");
        goto done;
    }
    d.normal = v3_norm(n);
    if (has_up) {
        if (!(v3_len(v3_cross(v3_norm(top), d.normal)) > 1e-3f)) {
            mcp_fail(c, "\"up\" runs along the normal: give a direction on the surface (where the picture's top points)");
            goto done;
        }
        d.up = top;
    }
    pm = texposmap_build(m, t->slot, t->width, t->height, t->tiles, t->tile_count, 2);
    if (!pm) {
        mcp_fail(c, "out of memory mapping the mesh to the texture");
        goto done;
    }
    // the blocks a ball around the decal's box reaches bound what gets written
    double work = 0;
    size_t blocks = 0;
    float reach = sqrtf(0.25f * (d.width * d.width + d.height * d.height) + d.depth * d.depth);
    paint_cost(t, pm, NULL, &d.center, 1, reach, &work, &blocks);
    if (!paint_memory_fits(c, t, &values, false, blocks)) goto done;
    TexLayer* l = &t->layers[layer];
    if (!texlayer_copy(&keep, l)) {
        mcp_fail(c, "out of memory");
        goto done;
    }
    kept = true;
    McpPaintReport rep;
    memset(&rep, 0, sizeof rep);
    int ran = !paint_prepare_layer(texpaint_data(s), t, l, false) ? -1 : mcp_paint_decal(t, l, pm, &d, opacity, &values, &rep);
    if (!paint_commit(c, "decal", obj, t, l, &keep, &kept, ran, &rep)) goto done;
    if (!rep.texels) {
        rep.missed = 1;
        snprintf(hidden, sizeof hidden, "no texel was reached: nothing was painted (the box misses this set's faces, they are turned "
                                        "away from \"normal\", or the picture is clear there)");
    } else if (!l->visible) {
        snprintf(hidden, sizeof hidden, "the layer \"%s\" is hidden: texture_layer visible shows it", l->name);
    }
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_paint_report(&w, s->objects[obj].name, t, l, &rep);
    jw_key(&w, "image");
    jw_arr_begin(&w);
    jw_int(&w, img.w);
    jw_int(&w, img.h);
    jw_arr_end(&w);
    jw_key(&w, "size");
    jw_arr_begin(&w);
    mcp_jw_num(&w, width);
    mcp_jw_num(&w, height);
    jw_arr_end(&w);
    jw_warnings(&w, warning, hidden);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
done:
    if (kept) texlayer_free(&keep);
    texposmap_free(pm);
    mcp_raster_free(&img);
    return MCP_DONE;
}

/// --- image_create ---------------------------------------------------------------------------------------------------
// An image of the AI's own for the Image / Environment Texture nodes, never a file path: a PNG, a Radiance .hdr or an
// OpenEXR sent inline, or a generated one. The file's bytes become a packed file (packfile.h) under a name that is no
// file on any disk, "tlmcp:/<hash>_<w>x<h>/<name>.<png|hdr|exr>": the .tlend carries them ("tlpacked") and every reader
// of the path gets the copy in the cache folder. The undo keeps the image list only; the bytes stay in the cache folder
// (not in memory).

#define MCP_IMAGE_PREFIX PACKFILE_VIRTUAL_PREFIX
#define MCP_IMAGE_MAX_SIDE 4096                      // generated
#define MCP_IMAGE_MAX_COUNT 64                       // images made this way in one scene (and the generated ones)
#define MCP_IMAGE_MAX_TOTAL ((size_t)32 << 20)       // their pixels in all: the image cache takes 4 to 12 bytes each
#define MCP_IMAGE_NAME_BYTES 63
#define MCP_IMAGE_FLOAT_WEIGHT 3                     // a float image takes 24 bytes a pixel in the cache: it counts as 3
// Float images sent inline (hdr_base64): checked from the header, before the decoder allocates for them
#define MCP_HDR_MAX_BYTES ((size_t)8 << 20)          // the file
#define MCP_HDR_MAX_SIDE 4096
#define MCP_HDR_MAX_PIXELS (2048 * 2048)             // decoding takes 16 bytes each (64 MB)
#define MCP_HDR_MAX_CHANNELS 8                       // OpenEXR
#define MCP_HDR_MAX_VALUE 1e8f                       // a sun is about 1e5; more only breaks the World's importance map

static bool path_has_float_ext(const char* path) {
    size_t n = strlen(path);
    return n > 4 && (strcmp(path + n - 4, ".hdr") == 0 || strcmp(path + n - 4, ".exr") == 0);
}

// The images of the scene that count for the budget: how many, and their pixels.
static size_t made_image_pixels(const Scene* s, int* count) {
    size_t total = 0;
    *count = 0;
    for (int i = 0; i < s->image_count; i++) {
        ImageGen g;
        unsigned long long hash;
        int w = 0, h = 0;
        if (imagelib_generated_params(s->images[i].path, &g)) w = g.width, h = g.height;
        else if (sscanf(s->images[i].path, MCP_IMAGE_PREFIX "%llx_%dx%d/", &hash, &w, &h) != 3) continue;
        if (w > 0 && h > 0) total += (size_t)w * (size_t)h * (path_has_float_ext(s->images[i].path) ? MCP_IMAGE_FLOAT_WEIGHT : 1);
        (*count)++;
    }
    return total;
}

static bool image_budget(McpCall* c, size_t pixels) {
    int count;
    size_t have = made_image_pixels(c->host->scene, &count);
    if (count < MCP_IMAGE_MAX_COUNT && have + pixels <= MCP_IMAGE_MAX_TOTAL) return true;
    mcp_fail(c, "the scene's own images would pass %d images or %d megapixels in all (it has %d with %.1f, this one has %.1f; an "
                "HDR pixel counts 3): use smaller images or reuse one",
             MCP_IMAGE_MAX_COUNT, (int)(MCP_IMAGE_MAX_TOTAL >> 20), count, (double)have / 1048576.0, (double)pixels / 1048576.0);
    return false;
}

// The file name inside the virtual path: letters, digits, '-' and '_' of the image's name.
static void image_file_name(const char* name, const char* ext, char* out, size_t cap) {
    size_t n = 0;
    for (const char* p = name; *p && n + 5 < cap && n < 40; p++) {
        char ch = *p;
        bool keep = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '-' || ch == '_';
        out[n++] = keep ? ch : '_';
    }
    snprintf(out + n, cap - n, ".%s", ext);
}

// packfile_hash_file's hash (1 MB chunks), of bytes in memory.
static uint64_t bytes_hash(const uint8_t* data, size_t len) {
    uint64_t h = 0x7470616B;
    for (size_t at = 0; at < len; at += 1u << 20) {
        size_t n = len - at < (1u << 20) ? len - at : (1u << 20);
        h = packfile_hash(data + at, n, h ^ at);
    }
    return h ? h : 1;
}

// The packed copy of `key` in the cache folder, written when missing, and registered. The name is the one a .tlend
// being opened gives it (fileio.c, load_external).
static bool pack_bytes(const char* key, const uint8_t* data, size_t len, uint64_t hash) {
    char dir[1024], cache[PACKFILE_PATH_LEN], tmp[PACKFILE_PATH_LEN + 8];
    if (!packfile_cache_dir(dir, sizeof dir)) return false;
    const char* base = strrchr(key, '/') + 1;
    snprintf(cache, sizeof cache, "%s/%016llx_%s", dir, (unsigned long long)hash, base);
    snprintf(tmp, sizeof tmp, "%s.tmp", cache);
    FILE* f = tl_fopen(tmp, "wb");
    bool ok = f && fwrite(data, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = false;
    if (ok) ok = tl_replace_file(tmp, cache);
    if (!ok) {
        tl_remove_file(tmp);
        return false;
    }
    return packfile_add_cached(key, cache, len, hash);
}

static int answer_image(McpCall* c, int index, int w, int h, const float* float_max) { // float_max: a float image's
    const SceneImage* im = &c->host->scene->images[index];
    JsonWriter jw;
    jw_init(&jw);
    jw_obj_begin(&jw);
    jw_kstr(&jw, "image", im->path); // edit_material add_nodes takes it as "image"
    jw_kstr(&jw, "name", im->name);
    jw_key(&jw, "size");
    jw_arr_begin(&jw);
    jw_int(&jw, w);
    jw_int(&jw, h);
    jw_arr_end(&jw);
    jw_kstr(&jw, "colorspace", imagelib_colorspace_name(im->colorspace));
    if (float_max) {
        jw_kbool(&jw, "float", true);
        jw_key(&jw, "max"); // the brightest channel value
        mcp_jw_num(&jw, *float_max);
    }
    jw_obj_end(&jw);
    mcp_put_json(c, &jw);
    return MCP_DONE;
}

static int create_generated(McpCall* c, const char* name, int colorspace) {
    const JsonValue* a = mcp_arg(c, "fill");
    static const char* const form = "\"fill\" is {type: blank, uv_grid or color_grid; color: [r,g,b] (blank); width, height}";
    if (a->type != JSON_OBJECT) return mcp_fail(c, "%s", form);
    for (uint32_t i = 0; i < a->count; i++) {
        const char* k = a->members[i].key;
        if (strcmp(k, "type") && strcmp(k, "color") && strcmp(k, "width") && strcmp(k, "height"))
            return mcp_fail(c, "\"fill\" has no \"%.40s\"; %s", k, form);
    }
    int type = IMAGE_GEN_BLANK;
    const JsonValue* v = json_get(a, "type");
    if (v) {
        static const char* const types[IMAGE_GEN_COUNT] = { "blank", "uv_grid", "color_grid" };
        type = -1;
        for (int i = 0; v->type == JSON_STRING && i < IMAGE_GEN_COUNT; i++)
            if (strcmp(v->str, types[i]) == 0) type = i;
        if (type < 0) return mcp_fail(c, "\"fill\".type is blank, uv_grid or color_grid");
    }
    int size[2] = { 1024, 1024 };
    for (int k = 0; k < 2; k++) {
        v = json_get(a, k ? "height" : "width");
        if (!v) continue;
        if (v->type != JSON_NUMBER || !(v->num >= 1 && v->num <= MCP_IMAGE_MAX_SIDE) || v->num != floor(v->num))
            return mcp_fail(c, "\"fill\".width and height are 1 to %d pixels", MCP_IMAGE_MAX_SIDE);
        size[k] = (int)v->num;
    }
    float color[4] = { 0, 0, 0, 1 };
    v = json_get(a, "color");
    if (v && !text_color(v, color)) return mcp_fail(c, "\"fill\".color is [r,g,b] or [r,g,b,a], each 0 to 1 (sRGB)");
    if (!image_budget(c, (size_t)size[0] * (size_t)size[1])) return MCP_DONE;
    Scene* s = c->host->scene;
    int index = imagelib_new_generated(s, name, type, size[0], size[1], color);
    if (index < 0) return mcp_fail(c, "out of memory adding the image");
    imagelib_set_colorspace(s, index, colorspace);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "image_create %s", s->images[index].name);
    return answer_image(c, index, size[0], size[1], NULL);
}

// The checked bytes of a picture (a PNG, or a float image when float_max is given) become a packed image of the scene.
static int add_packed_image(McpCall* c, const char* name, const char* ext, const uint8_t* data, size_t len, int w, int h,
                            int colorspace, const float* float_max) {
    uint64_t hash = bytes_hash(data, len);
    char file[64], key[TL_IMAGE_PATH_LEN];
    image_file_name(name, ext, file, sizeof file);
    snprintf(key, sizeof key, MCP_IMAGE_PREFIX "%016llx_%dx%d/%s", (unsigned long long)hash, w, h, file);
    Scene* s = c->host->scene;
    int index = imagelib_find(s, key);
    if (index >= 0 && s->images[index].colorspace != colorspace) {
        mcp_fail(c, "this picture is already the image \"%s\" with the color space %s: use another \"name\" for a second one",
                 s->images[index].name, imagelib_colorspace_name(s->images[index].colorspace));
    } else if (index >= 0 && packfile_is_packed(key)) {
        answer_image(c, index, w, h, float_max); // the same picture again: nothing changes
    } else if (index < 0 && !image_budget(c, (size_t)w * (size_t)h * (float_max ? MCP_IMAGE_FLOAT_WEIGHT : 1))) {
    } else if (!pack_bytes(key, data, len, hash)) {
        mcp_fail(c, "the picture could not be written to the program's cache folder (disk full?)");
    } else {
        index = imagelib_add(s, key, name, colorspace);
        if (index < 0) {
            packfile_remove(key);
            mcp_fail(c, "out of memory adding the image");
        } else {
            image_cache_reload(key);
            c->changed = true;
            snprintf(c->undo_label, sizeof c->undo_label, "image_create %s", s->images[index].name);
            answer_image(c, index, w, h, float_max);
        }
    }
    return MCP_DONE;
}

static uint32_t exr_u32(const uint8_t* p) {
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

// The size a Radiance file says it has (its resolution line, as image_hdr.c reads it). NULL, or what is wrong.
static const char* radiance_header(const uint8_t* d, size_t n, int64_t* w, int64_t* h) {
    static const char* const bad = "its header has no resolution line (\"-Y height +X width\")";
    size_t p = 0, start, len;
    do { // the header's lines, up to an empty one
        start = p;
        while (p < n && d[p] != '\n') p++;
        if (p >= n) return bad;
        len = p++ - start;
    } while (len);
    char res[64];
    start = p;
    while (p < n && d[p] != '\n' && p - start < sizeof res - 1) p++;
    if (p >= n) return bad;
    memcpy(res, d + start, p - start);
    res[p - start] = '\0';
    char ys, ya, xs, xa;
    int ih = 0, iw = 0;
    if (sscanf(res, "%c%c %d %c%c %d", &ys, &ya, &ih, &xs, &xa, &iw) != 6 || ya != 'Y' || xa != 'X') return bad;
    *w = iw;
    *h = ih;
    return NULL;
}

// An OpenEXR's header, walked as image_exr.c walks it, and only the plain kind: one scanline part, a few channels, one
// each of channels, compression and dataWindow (what the decoder allocates comes from these). NULL, or what is wrong.
static const char* exr_header(const uint8_t* d, size_t n, int64_t* w, int64_t* h) {
    static const char* const bad = "its header is damaged or cut";
    static const char* const kind = "only plain OpenEXR files are taken: scanline, one part, no tiles, no deep data";
    if (n < 9) return bad;
    uint32_t version = exr_u32(d + 4);
    if (version & (0x200 | 0x800 | 0x1000)) return kind;
    int channels = 0, compression = 0, window = 0;
    size_t p = 8;
    while (p < n && d[p]) {
        const char* name = (const char*)d + p;
        size_t nl = strnlen(name, n - p);
        if (p + nl + 1 >= n) return bad;
        size_t tl = strnlen(name + nl + 1, n - p - nl - 1);
        p += nl + tl + 2;
        if (p > n || n - p < 4) return bad;
        size_t size = exr_u32(d + p);
        p += 4;
        if (size > n - p) return bad;
        const uint8_t* v = d + p;
        if (!strcmp(name, "tiles")) return kind;
        if (!strcmp(name, "channels")) {
            int count = 0;
            for (size_t q = 0; q < size && v[q]; count++) {
                size_t cl = strnlen((const char*)v + q, size - q);
                if (q + cl + 17 > size) return bad;
                q += cl + 1;
                if (exr_u32(v + q) > 2 || exr_u32(v + q + 8) != 1 || exr_u32(v + q + 12) != 1)
                    return "its channels must be half, float or uint, not subsampled";
                q += 16;
                if (count >= MCP_HDR_MAX_CHANNELS) return "it has too many channels (at most 8: send an RGB or RGBA picture)";
            }
            if (!count || channels++) return bad;
        } else if (!strcmp(name, "compression")) {
            if (size < 1 || compression++) return bad;
            if (v[0] > 4) return "its compression must be none, RLE, ZIPS, ZIP or PIZ";
        } else if (!strcmp(name, "dataWindow")) {
            if (size < 16 || window++) return bad;
            *w = (int64_t)(int32_t)exr_u32(v + 8) - (int32_t)exr_u32(v) + 1;
            *h = (int64_t)(int32_t)exr_u32(v + 12) - (int32_t)exr_u32(v + 4) + 1;
        }
        p += size;
    }
    return p < n && channels && window ? NULL : bad;
}

// "hdr_base64": a Radiance .hdr or an OpenEXR sent inline, validated whole (header limits, then a full decode whose
// floats are not kept).
static int create_float_image(McpCall* c, const char* name) {
    static const char* const form = "\"hdr_base64\" is the bytes of a Radiance .hdr or OpenEXR file as base64 (a path or a URL is "
                                    "never read)";
    const JsonValue* v = mcp_arg(c, "hdr_base64");
    if (v->type != JSON_STRING || !v->str[0]) return mcp_fail(c, "%s", form);
    const char* text = v->str;
    if (strncmp(text, "data:", 5) == 0) {
        const char* comma = strstr(text, ";base64,");
        if (comma) text = comma + 8;
    }
    size_t chars = strlen(text), most = (MCP_HDR_MAX_BYTES + 2) / 3 * 4;
    if (chars > most + most / 32)
        return mcp_fail(c, "\"hdr_base64\" is too long: a file of at most 8 MB (use a smaller sky, or the .hdr or ZIP compression)");
    for (size_t i = 0; i < chars; i++) { // the decoder skips what is not base64: a path or a URL must not get that far
        char ch = text[i];
        bool ok = (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') || (ch >= '0' && ch <= '9') || ch == '+' || ch == '/' ||
                  ch == '=' || ch == '-' || ch == '_' || ch == ' ' || ch == '\n' || ch == '\r' || ch == '\t';
        if (!ok) return mcp_fail(c, "%s", form);
    }
    size_t len = 0;
    uint8_t* data = gltf_base64_decode(text, chars, &len);
    if (!data) return mcp_fail(c, "out of memory reading the picture");
    int64_t w = 0, h = 0;
    bool exr = len >= 4 && data[0] == 0x76 && data[1] == 0x2f && data[2] == 0x31 && data[3] == 0x01;
    bool radiance = (len >= 10 && memcmp(data, "#?RADIANCE", 10) == 0) || (len >= 6 && memcmp(data, "#?RGBE", 6) == 0);
    const char* wrong = NULL;
    if (len > MCP_HDR_MAX_BYTES) wrong = "the file has more than 8 MB";
    else if (!exr && !radiance) wrong = "it is neither a Radiance .hdr nor an OpenEXR file";
    else wrong = exr ? exr_header(data, len, &w, &h) : radiance_header(data, len, &w, &h);
    if (wrong) {
        mcp_fail(c, "\"hdr_base64\": %s", wrong);
    } else if (w < 1 || h < 1 || w > MCP_HDR_MAX_SIDE || h > MCP_HDR_MAX_SIDE || w * h > MCP_HDR_MAX_PIXELS) {
        mcp_fail(c, "\"hdr_base64\" is %lld x %lld pixels: at most %d a side and %d pixels in all (2048 x 1024 is a good sky)",
                 (long long)w, (long long)h, MCP_HDR_MAX_SIDE, MCP_HDR_MAX_PIXELS);
    } else {
        char err[160] = "";
        int dw = 0, dh = 0;
        float* px = hdr_decode_rgba(data, len, &dw, &dh, err, sizeof err);
        float max = 0.0f;
        bool finite = true;
        for (size_t i = 0; px && finite && i < (size_t)dw * (size_t)dh * 4; i++) {
            if ((i & 3) == 3) continue;
            finite = isfinite(px[i]) && fabsf(px[i]) <= MCP_HDR_MAX_VALUE;
            if (finite && px[i] > max) max = px[i];
        }
        if (!px || dw != (int)w || dh != (int)h)
            mcp_fail(c, "\"hdr_base64\" is a damaged or unsupported picture (it could not be decoded)");
        else if (!finite) mcp_fail(c, "\"hdr_base64\" has values that are not finite or are above %g: fix the picture", MCP_HDR_MAX_VALUE);
        free(px);
        if (px && dw == (int)w && dh == (int)h && finite)
            add_packed_image(c, name, exr ? "exr" : "hdr", data, len, dw, dh, IMAGE_COLORSPACE_NONCOLOR, &max);
    }
    free(data);
    return MCP_DONE;
}

static int t_image_create(McpCall* c) {
    static const char* const keys[] = { "name", "png_base64", "hdr_base64", "fill", "colorspace", NULL };
    if (!known_keys(c, "image_create", keys)) return MCP_DONE;
    const char* name = mcp_arg_str(c, "name", NULL);
    if (!name || !name[0] || strlen(name) > MCP_IMAGE_NAME_BYTES)
        return mcp_fail(c, "\"name\" is the image's name, 1 to %d bytes", MCP_IMAGE_NAME_BYTES);
    bool has_png = mcp_arg(c, "png_base64") != NULL, has_fill = mcp_arg(c, "fill") != NULL;
    bool has_hdr = mcp_arg(c, "hdr_base64") != NULL;
    if (has_png + has_fill + has_hdr != 1)
        return mcp_fail(c, "image_create takes one picture: png_base64 or fill (or hdr_base64), not two and not none");
    const JsonValue* v = mcp_arg(c, "colorspace");
    if (has_hdr && v) return mcp_fail(c, "a .hdr or .exr is linear: leave \"colorspace\" out");
    int colorspace = IMAGE_COLORSPACE_SRGB;
    if (v) {
        if (v->type == JSON_STRING && strcmp(v->str, "Non-Color") == 0) colorspace = IMAGE_COLORSPACE_NONCOLOR;
        else if (v->type != JSON_STRING || strcmp(v->str, "sRGB") != 0)
            return mcp_fail(c, "\"colorspace\" is \"sRGB\" (colors, the default) or \"Non-Color\" (roughness, normal, masks)");
    }
    if (has_fill) return create_generated(c, name, colorspace);
    if (has_hdr) return create_float_image(c, name);

    // mcp_arg_png validates everything (base64 only, size, header, a full decode); the pixels are not kept
    McpRaster img;
    if (!mcp_arg_png(c, "png_base64", &img)) return MCP_DONE;
    int w = img.w, h = img.h;
    mcp_raster_free(&img);
    const char* text = mcp_arg(c, "png_base64")->str;
    if (strncmp(text, "data:image/png;base64,", 22) == 0) text += 22;
    size_t len = 0;
    uint8_t* data = gltf_base64_decode(text, strlen(text), &len);
    if (!data) return mcp_fail(c, "out of memory reading the PNG");
    add_packed_image(c, name, "png", data, len, w, h, colorspace, NULL);
    free(data);
    return MCP_DONE;
}

/// --- bake_maps ------------------------------------------------------------------------------------------------------
// The set's mesh maps (meshmaps.h), the app's Bake Mesh Maps: synchronous, on the CPU (cpu_rays: no GPU), the main
// thread waits. A call is bounded before anything is allocated: the samples, the rays and the memory. The maps of
// before that are not baked again are copied into the new TexMaps (the old one is shared with the undo steps).

#define BAKE_DEF_AO_RAYS 32
#define BAKE_MAX_SAMPLES ((uint64_t)1 << 26)   // pixels x antialiasing^2, over the set's tiles
#define BAKE_MAX_RAYS ((uint64_t)1 << 28)      // pixels x ao_rays, once for ao and once for thickness
#define BAKE_MAX_BYTES ((uint64_t)768 << 20)   // the set's new maps plus the baker's per pixel work buffers
#define BAKE_MAX_TRIS ((uint64_t)4000000)      // the mesh and the high ones, evaluated
#define BAKE_MAX_HIGH 64                       // MeshMapSettings.high_objects

static const struct {
    const char* id;
    int map;
} k_bake_maps[] = {
    { "normal", MESHMAP_NORMAL },       { "ao", MESHMAP_AO },
    { "curvature", MESHMAP_CURVATURE }, { "thickness", MESHMAP_THICKNESS },
    { "position", MESHMAP_POSITION },   { "world_normal", MESHMAP_WORLD_NORMAL },
    { "id", MESHMAP_ID },               { "height", MESHMAP_HEIGHT },
};
#define BAKE_MAP_COUNT ((int)(sizeof k_bake_maps / sizeof k_bake_maps[0]))

static int bake_map_find(const JsonValue* v) {
    for (int i = 0; v && v->type == JSON_STRING && i < BAKE_MAP_COUNT; i++)
        if (strcmp(v->str, k_bake_maps[i].id) == 0) return k_bake_maps[i].map;
    return -1;
}

// "high": the names of the other mesh objects whose detail goes onto this one; false after mcp_fail.
static bool bake_high(McpCall* c, int low, MeshMapSettings* set, uint64_t* tris) {
    const JsonValue* v = mcp_arg(c, "high");
    if (!v) return true;
    bool ok = v->type == JSON_ARRAY && v->count <= BAKE_MAX_HIGH;
    for (uint32_t i = 0; ok && i < v->count; i++) ok = v->items[i].type == JSON_STRING;
    if (!ok) {
        mcp_fail(c, "\"high\" is a list of up to %d mesh object names", BAKE_MAX_HIGH);
        return false;
    }
    Scene* s = c->host->scene;
    for (uint32_t i = 0; i < v->count; i++) {
        int o = mcp_find_object(s, v->items[i].str);
        if (o < 0) {
            mcp_fail(c, "no object named \"%.60s\" (list_objects has the names)", v->items[i].str);
            return false;
        }
        if (o == low) {
            mcp_fail(c, "\"high\" lists the other objects: \"%s\" is the object itself (without \"high\" its own shape is baked)",
                     s->objects[o].name);
            return false;
        }
        const Mesh* m = object_has_mesh(&s->objects[o]) ? object_eval_mesh(s, &s->objects[o]) : NULL;
        if (!m || !m->face_count) {
            mcp_fail(c, "\"%s\" in \"high\" is not a mesh with faces", s->objects[o].name);
            return false;
        }
        *tris += m->rindex_count / 3;
        set->high_objects[set->high_count++] = o;
    }
    return true;
}

static uint64_t bake_map_bytes(unsigned mask, uint64_t pixels) {
    uint64_t n = 0;
    for (int m = 0; m < MESHMAP_COUNT; m++)
        if (mask & (1u << m)) n += (uint64_t)meshmaps_channels((MeshMapType)m) * sizeof(float) * pixels;
    return n;
}

static bool teximage_clone(TexImage* dst, const TexImage* src) {
    if (!teximage_alloc(dst, src->width, src->height, src->channels)) return false;
    memcpy(dst->data, src->data, sizeof(float) * (size_t)src->width * src->height * src->channels);
    return true;
}

// {channels, mean, min, max} of a baked map over the texels of the UV islands (the opacity map of the same bake).
static void jw_map_stats(JsonWriter* w, const TexMaps* m, int map, uint64_t* covered_out) {
    int ch = meshmaps_channels((MeshMapType)map);
    double sum[3] = { 0 };
    float lo[3] = { 1e30f, 1e30f, 1e30f }, hi[3] = { -1e30f, -1e30f, -1e30f };
    uint64_t n = 0;
    for (int tl = 0; tl < m->tile_count; tl++) {
        const TexImage* im = &m->tiles[tl].map[map];
        const TexImage* cover = &m->tiles[tl].map[MESHMAP_OPACITY];
        size_t pixels = (size_t)im->width * im->height;
        for (size_t i = 0; im->data && cover->data && i < pixels; i++) {
            if (!(cover->data[i] > 0.5f)) continue;
            for (int k = 0; k < ch; k++) {
                float v = im->data[i * ch + k];
                sum[k] += v;
                lo[k] = fminf(lo[k], v);
                hi[k] = fmaxf(hi[k], v);
            }
            n++;
        }
    }
    *covered_out = n;
    jw_obj_begin(w);
    jw_key(w, "channels");
    jw_int(w, ch);
    static const char* const names[] = { "mean", "min", "max" };
    for (int q = 0; q < 3; q++) {
        jw_key(w, names[q]);
        jw_arr_begin(w);
        for (int k = 0; k < ch; k++) mcp_jw_num(w, !n ? 0.0 : q == 0 ? sum[k] / (double)n : q == 1 ? lo[k] : hi[k]);
        jw_arr_end(w);
    }
    jw_obj_end(w);
}

static bool bake_preview(McpCall* c, const TexImage* im, int max_size, int* out_w, int* out_h) {
    uint8_t* rgba = malloc((size_t)im->width * im->height * 4);
    if (!rgba) return false;
    for (int y = 0; y < im->height; y++) { // the maps' first row is the bottom
        const float* from = im->data + (size_t)(im->height - 1 - y) * im->width * im->channels;
        uint8_t* to = rgba + (size_t)y * im->width * 4;
        for (int x = 0; x < im->width; x++, from += im->channels, to += 4) {
            for (int k = 0; k < 3; k++) to[k] = (uint8_t)(fminf(fmaxf(from[im->channels > 1 ? k : 0], 0.0f), 1.0f) * 255.0f + 0.5f);
            to[3] = 255;
        }
    }
    bool ok = mcp_png(c, rgba, im->width, im->height, max_size, out_w, out_h);
    free(rgba);
    return ok;
}

static int t_bake_maps(McpCall* c) {
    static const char* const keys[] = { "object", "set", "maps", "high", "ao_rays", "antialiasing", "preview", "max_size", NULL };
    if (!known_keys(c, "bake_maps", keys)) return MCP_DONE;
    int obj;
    TexProject* p;
    TexSet* t;
    if (!need_set(c, &obj, &p, &t)) return MCP_DONE;
    Scene* s = c->host->scene;
    char list[160] = "";
    for (int i = 0; i < BAKE_MAP_COUNT; i++) snprintf(list + strlen(list), sizeof list - strlen(list), " %s", k_bake_maps[i].id);
    unsigned wanted = 0;
    const JsonValue* v = mcp_arg(c, "maps");
    bool ok = v && v->type == JSON_ARRAY && v->count > 0;
    for (uint32_t i = 0; ok && i < v->count; i++) {
        int map = bake_map_find(&v->items[i]);
        ok = map >= 0;
        if (ok) wanted |= 1u << map;
    }
    if (!ok) return mcp_fail(c, "\"maps\" is the list of the maps to bake, from:%s", list);
    MeshMapSettings set;
    meshmaps_settings_default(&set);
    set.antialiasing = 1;
    set.ao_rays = BAKE_DEF_AO_RAYS;
    v = mcp_arg(c, "ao_rays");
    if (v) {
        if (v->type != JSON_NUMBER || !(v->num >= 1 && v->num <= MCP_BAKE_MAX_AO_RAYS) || v->num != floor(v->num))
            return mcp_fail(c, "\"ao_rays\" is 1 to %d (default %d)", MCP_BAKE_MAX_AO_RAYS, BAKE_DEF_AO_RAYS);
        set.ao_rays = (int)v->num;
    }
    v = mcp_arg(c, "antialiasing");
    if (v) {
        if (v->type != JSON_NUMBER || (v->num != 1 && v->num != 2 && v->num != 4))
            return mcp_fail(c, "\"antialiasing\" is 1, 2 or 4 samples per pixel side (default 1)");
        set.antialiasing = (int)v->num;
    }
    int preview = -1, max_size = 512;
    v = mcp_arg(c, "preview");
    if (v) {
        preview = bake_map_find(v);
        if (preview < 0 || !(wanted & (1u << preview)))
            return mcp_fail(c, "\"preview\" is one of the maps asked in \"maps\": its picture comes with the answer");
    }
    v = mcp_arg(c, "max_size");
    if (v) {
        if (v->type != JSON_NUMBER || !(v->num >= 32 && v->num <= MCP_TEX_PREVIEW_MAX))
            return mcp_fail(c, "\"max_size\" (of the preview) is 32 to %d", MCP_TEX_PREVIEW_MAX);
        max_size = (int)v->num;
    }
    scene_update_world(s);
    const Mesh* low = object_eval_mesh(s, &s->objects[obj]);
    if (!uv_has_area(low)) return mcp_fail(c, "\"%s\" has no UVs to bake into: call uv_unwrap first", s->objects[obj].name);
    uint64_t tris = low->rindex_count / 3;
    if (!bake_high(c, obj, &set, &tris)) return MCP_DONE;
    if (tris > BAKE_MAX_TRIS)
        return mcp_fail(c, "the meshes have %llu triangles, at most %llu in a bake: lower the Subdivision or Multires, or list less "
                           "in \"high\"",
                        (unsigned long long)tris, (unsigned long long)BAKE_MAX_TRIS);
    // the maps are the set's size, halved until it fits MCP_TEX_MAX_RES
    int width = t->width, height = t->height;
    while (width > MCP_TEX_MAX_RES || height > MCP_TEX_MAX_RES) width /= 2, height /= 2;
    set.width = width;
    set.height = height;
    set.material_slot = t->slot;
    set.cpu_rays = true;
    set.id_source = set.high_count ? 0 : 3; // the app's: the high one's material colors, else the mesh's loose parts
    set.map_mask = wanted | (1u << MESHMAP_OPACITY); // the coverage: what the numbers are taken over
    // the work and the memory, before anything is allocated
    uint64_t pixels = (uint64_t)width * height * t->tile_count;
    uint64_t samples = pixels * (uint64_t)(set.antialiasing * set.antialiasing);
    if (samples > BAKE_MAX_SAMPLES)
        return mcp_fail(c, "too many samples for one call (%llu million, at most %llu): use a lower \"antialiasing\" or a smaller "
                           "texture (texture_create replace)",
                        (unsigned long long)(samples >> 20), (unsigned long long)(BAKE_MAX_SAMPLES >> 20));
    uint64_t rays = pixels * (uint64_t)set.ao_rays *
                    (uint64_t)(((wanted >> MESHMAP_AO) & 1u) + ((wanted >> MESHMAP_THICKNESS) & 1u));
    if (rays > BAKE_MAX_RAYS)
        return mcp_fail(c, "too many rays for one call (%llu million, at most %llu): use fewer \"ao_rays\", bake ao and thickness "
                           "apart, or a smaller texture",
                        (unsigned long long)(rays >> 20), (unsigned long long)(BAKE_MAX_RAYS >> 20));
    const TexMaps* old = t->maps;
    unsigned kept = 0;
    uint64_t bytes = bake_map_bytes(set.map_mask, pixels) +
                     (uint64_t)width * height * (((wanted >> MESHMAP_CURVATURE) & 1u) ? 36 : 4);
    for (int tl = 0; old && tl < old->tile_count && tl < t->tile_count; tl++)
        for (int m = 0; m < MESHMAP_COUNT; m++) {
            const TexImage* im = &old->tiles[tl].map[m];
            if ((set.map_mask & (1u << m)) || !im->data) continue;
            kept |= 1u << m;
            bytes += sizeof(float) * (uint64_t)im->width * im->height * im->channels;
        }
    if (bytes > BAKE_MAX_BYTES)
        return mcp_fail(c, "the maps would take %llu MB of memory, at most %llu in a bake: ask fewer \"maps\" or use a smaller "
                           "texture (texture_create replace)",
                        (unsigned long long)(bytes >> 20), (unsigned long long)(BAKE_MAX_BYTES >> 20));

    TexMaps* made = calloc(1, sizeof *made);
    if (made) made->tiles = calloc((size_t)t->tile_count, sizeof *made->tiles);
    if (!made || !made->tiles) {
        free(made);
        return mcp_fail(c, "out of memory baking");
    }
    made->refs = 1;
    made->tile_count = t->tile_count;
    made->serial = old ? old->serial + 1 : 1;
    double t0 = tl_time_seconds();
    char err[240] = "";
    for (int tl = 0; tl < t->tile_count; tl++) {
        MeshMapSettings one = set;
        one.uv_tile = t->udim && t->tiles ? t->tiles[tl] : 0;
        bool done = meshmaps_bake(s, obj, &one, &made->tiles[tl], 0, err, sizeof err);
        for (int m = 0; done && old && tl < old->tile_count && m < MESHMAP_COUNT; m++)
            if ((kept & (1u << m)) && old->tiles[tl].map[m].data) done = teximage_clone(&made->tiles[tl].map[m], &old->tiles[tl].map[m]);
        if (!done) {
            texmaps_unref(made);
            return mcp_fail(c, "the bake failed (%s): nothing was changed; try a smaller texture", err[0] ? err : "out of memory");
        }
    }
    double seconds = tl_time_seconds() - t0;
    made->settings = set;
    made->settings.map_mask |= kept;
    int pw = 0, ph = 0;
    if (preview >= 0 && !bake_preview(c, &made->tiles[0].map[preview], max_size, &pw, &ph)) {
        texmaps_unref(made);
        return mcp_fail(c, "out of memory making the preview: nothing was changed");
    }
    texmaps_unref(t->maps);
    t->maps = made;
    texset_touch(t);
    texpaint_images_stale(s);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "bake_maps %s", s->objects[obj].name);

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    jw_kstr(&w, "set", t->name);
    jw_key(&w, "size");
    jw_arr_begin(&w);
    jw_int(&w, width);
    jw_int(&w, height);
    jw_arr_end(&w);
    uint64_t covered = 0;
    jw_key(&w, "maps");
    jw_obj_begin(&w);
    for (int i = 0; i < BAKE_MAP_COUNT; i++) {
        if (!(wanted & (1u << k_bake_maps[i].map))) continue;
        jw_key(&w, k_bake_maps[i].id);
        jw_map_stats(&w, made, k_bake_maps[i].map, &covered);
    }
    jw_obj_end(&w);
    jw_key(&w, "covered");
    mcp_jw_num(&w, (double)covered / (double)pixels);
    jw_key(&w, "kept"); // the maps of earlier bakes the set still has
    jw_arr_begin(&w);
    for (int i = 0; i < BAKE_MAP_COUNT; i++)
        if (kept & (1u << k_bake_maps[i].map)) jw_str(&w, k_bake_maps[i].id);
    jw_arr_end(&w);
    jw_key(&w, "seconds");
    mcp_jw_num(&w, seconds);
    if (preview >= 0) {
        jw_key(&w, "width");
        jw_int(&w, pw);
        jw_key(&w, "height");
        jw_int(&w, ph);
    }
    if (!set.high_count && (wanted & ((1u << MESHMAP_NORMAL) | (1u << MESHMAP_HEIGHT))))
        jw_warnings(&w, "without \"high\" the normal and height maps are flat: list the detailed objects in \"high\"", "");
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- The table ------------------------------------------------------------------------------------------------------

static const McpToolInfo k_paint_tools[] = {
    { "image_create", "Create image",
      "An image of your own, saved inside the .tlend, never a file path: a PNG sent inline (png_base64: logo, label, tiling "
      "texture), a Radiance .hdr or OpenEXR sent inline (hdr_base64: your own HDRI, light above 1) or a generated one (fill). "
      "Answers \"image\": give it to edit_material add_nodes {type: ShaderNodeTexImage, image: ...} and link its Color, or to "
      "edit_world add_nodes {type: ShaderNodeTexEnvironment, image: ...} and link its Color to Background.Color. One undo step.",
      S_OBJ P_STR("name", "the image's name") ","
            P_STR("png_base64", "the bytes of a PNG as base64 (at most 8 MB and 2048 x 2048 pixels). Never a path") ","
            P_STR("hdr_base64", "the bytes of a .hdr or .exr (scanline; none, RLE, ZIPS, ZIP or PIZ) as base64: at most 8 MB, "
                                "4096 a side and 2048 x 2048 pixels in all (2048 x 1024 sky); linear, no colorspace. Never a path") ","
            P_ANY("fill", "instead of png_base64: {type: blank, uv_grid or color_grid; color: [r,g,b,a?]; width, height: 1..4096}") ","
            P_STR("colorspace", "sRGB (default) or Non-Color (roughness, normal, masks)")
            REQ("\"name\""),
      true, false, false, t_image_create },
    { "texture_create", "Create texture",
      "Gives a mesh with UVs a texture to paint: a texture set per material slot, in memory (saved inside the .tlend, never a "
      "file), linked to the object's materials so render_view shows it. Values are sRGB, 0..1.",
      S_OBJ P_STR("object", "mesh object with UVs (uv_unwrap)") ","
            P_NUM("resolution", "128 to 4096, power of two; default 1024") ","
            P_STR("template", "channel preset; default pbr_metal_rough") ","
            P_ANY("channels", "the channels instead of the preset's: basecolor metallic roughness normal height emissive opacity ...") ","
            P_ANY("base_color", "[r,g,b] of the bottom fill layer") "," P_NUM("roughness", "of the bottom fill layer") ","
            P_NUM("metallic", "of the bottom fill layer") "," P_BOOL("replace", "drop the texture the object has and start over")
            REQ("\"object\""),
      true, false, true, t_texture_create },
    { "texture_layer", "Texture layers",
      "Adds, selects, shows or hides and removes layers of a texture set (index 0 is the top).",
      S_OBJ P_STR("object", "textured mesh object") "," P_SET ","
            P_ANY("add", "{type: paint or fill, name?, fill?: {channel: value}, blend?, opacity?}: above the active layer, becomes active") ","
            P_ANY("active", "layer name or index") "," P_ANY("visible", "{layer name: true or false}") ","
            P_ANY("remove", "layer name or index") REQ("\"object\""),
      true, false, true, t_texture_layer },
    { "get_texture", "Read texture",
      "A picture of one channel of a texture set as the material sees it (all layers), with the mean, minimum and maximum over "
      "the texels on the mesh.",
      S_OBJ P_STR("object", "textured mesh object") "," P_SET "," P_STR("channel", "default basecolor") ","
            P_NUM("max_size", "longer side of the picture, 32 to 1024; default 512") REQ("\"object\""),
      false, false, false, t_get_texture },
    { "paint", "Paint texture",
      "One brush stroke on a layer of a texture set, one undo step: dabs at UV points (mode uv, radius in UV units) or at 3D "
      "points on the mesh (mode surface, radius in meters; only the side facing each dab, unless backface). Overlapping dabs "
      "do not build past the opacity. Check the result with get_texture or render_view.",
      S_OBJ P_STR("object", "textured mesh object") "," P_SET "," P_ANY("layer", "layer name or index (0 = top); default the active one") ","
            P_STR("mode", "uv or surface") "," P_ANY("points", "flat list: u,v per dab (0..1, v up) or x,y,z per dab; up to 20000 dabs") ","
            P_NUM("radius", "of a dab") "," P_NUM("hardness", "0 soft to 1 hard; default 0.5") "," P_NUM("opacity", "0 to 1; default 1") ","
            P_BOOL("backface", "surface: also paint faces turned away from the dab") ","
            P_ANY("values", "{channel: value}: sRGB [r,g,b] for colors, 0..1 for gray channels; mask: {mask: 0..1}") ","
            P_BOOL("mask", "paint the layer's mask (a black one is added when it has none)") ","
            P_STR("space", "surface: world (default) or local")
            REQ("\"object\",\"mode\",\"points\",\"radius\",\"values\""),
      true, false, false, t_paint },
    { "decal", "Apply decal",
      "A sticker or an inscription on a textured mesh, one undo step: an image sent inline (png_base64) or a text drawn with "
      "the system's font, projected on the surface around center along -normal. Only faces turned to the normal and within "
      "depth get it; seen from outside it reads the right way round, its top toward up. Check with render_view.",
      S_OBJ P_STR("object", "textured mesh object") "," P_SET "," P_ANY("layer", "layer name or index (0 = top); default the active one") ","
            P_STR("png_base64", "the bytes of a PNG as base64 (at most 8 MB and 2048 x 2048 pixels); its alpha is the shape. Never a path") ","
            P_ANY("text", "instead of png_base64: {string, height_px: 8..1024 per line, color: [r,g,b,a?], background?: [r,g,b,a?], pad?}") ","
            P_ANY("center", "[x,y,z] on the surface") "," P_ANY("normal", "[x,y,z] out of the surface; default the surface's at center") ","
            P_ANY("up", "[x,y,z] where the picture's top points; default the mesh's +Z (+Y on faces that look up or down)") ","
            P_NUM("width", "meters; width or height (or both, which stretches)") "," P_NUM("height", "meters") ","
            P_NUM("depth", "how far above and below center the surface may be; default a quarter of the smaller side") ","
            P_NUM("opacity", "0 to 1; default 1") ","
            P_ANY("values", "{channel: value} the other channels take under the picture, e.g. {roughness: 0.2}") ","
            P_STR("space", "world (default) or local")
            REQ("\"object\",\"center\""),
      true, false, false, t_decal },
    { "bake_maps", "Bake mesh maps",
      "Bakes the mesh maps of a texture set (Substance's Bake Mesh Maps: the smart materials and generators read them), one "
      "undo step; maps baked before stay. On the CPU, the call waits for it. With \"high\", their detail is projected onto "
      "the object (they must lie within 1% of its size from its surface; ao also darkens from them). Answers each map's mean, "
      "min and max on the UV islands and the picture of \"preview\".",
      S_OBJ P_STR("object", "textured mesh object (texture_create)") "," P_SET ","
            P_ANY("maps", "list from: normal ao curvature thickness position world_normal id height") ","
            P_ANY("high", "names of the detailed objects; without it the object's own shape") ","
            P_NUM("ao_rays", "of ao and thickness, 1 to 256; default 32") ","
            P_NUM("antialiasing", "1, 2 or 4; default 1") "," P_STR("preview", "one of the maps: its picture comes back") ","
            P_NUM("max_size", "longer side of the preview, 32 to 1024; default 512")
            REQ("\"object\",\"maps\""),
      true, false, false, t_bake_maps },
};

McpToolTable mcp_tools_paint_table(void) {
    return (McpToolTable){ k_paint_tools, (int)(sizeof k_paint_tools / sizeof k_paint_tools[0]) };
}

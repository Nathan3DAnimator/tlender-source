// The custom properties through the MCP (mcp_props.h).
#include "mcp_props.h"

#include "action.h"
#include "anim.h"
#include "armature.h"
#include "mcp_tool_util.h"
#include "rig.h"
#include "scene.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PROPS_MAX_ENTRIES 128 // entries of one add, remove or set
#define PROPS_NAME_MAX 40     // bytes of a name (rig.h's unique names keep this many)
#define PROPS_VALUE_MAX 1e7

static const char* const k_types[PROP_NUMBER_TYPES] = { "float", "int", "bool" };
static const char* const k_all_types[PROP_TYPE_COUNT] = { "float", "int", "bool", "string", "array", "group", "list", "id" };

// The numbers of one property while an entry is checked.
typedef struct PropNums {
    int type;
    double value, def, min, max, soft_min, soft_max;
    const char* desc; // NULL: unchanged
} PropNums;

// object and bone? of the call: *bone "" for the object itself. False after mcp_fail.
static bool arg_owner(McpCall* c, int* obj, const char** bone) {
    Scene* s = c->host->scene;
    if (mcp_need_object(c, "object", obj)) return false;
    *bone = "";
    const JsonValue* bv = mcp_arg(c, "bone");
    if (!bv || (bv->type == JSON_STRING && !bv->str[0])) return true;
    const Armature* a = s->objects[*obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[*obj]) : NULL;
    if (!a) {
        mcp_fail(c, "\"%s\" is not an armature: \"bone\" goes with an armature object", s->objects[*obj].name);
        return false;
    }
    int b = bv->type == JSON_STRING ? armature_find_bone(a, bv->str) : -1;
    if (b < 0) {
        mcp_fail(c, "\"%s\" has no bone \"%.63s\" (get_bones has the names)", s->objects[*obj].name,
                 bv->type == JSON_STRING ? bv->str : "");
        return false;
    }
    *bone = a->bones[b].name;
    return true;
}

static void owner_prop_names(const Scene* s, int obj, const char* bone, char* out, size_t cap) {
    size_t len = 0;
    snprintf(out, cap, "none");
    for (int i = 0; i < s->rig.prop_count && len + 56 < cap; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object == obj && !p->group[0] && strcmp(p->bone, bone) == 0)
            len += (size_t)snprintf(out + len, cap - len, "%s\"%s\"", len ? ", " : "", p->name);
    }
}

static void write_prop(JsonWriter* w, const CustomProp* p) {
    jw_obj_begin(w);
    jw_kstr(w, "name", p->name);
    jw_kstr(w, "type", p->type >= 0 && p->type < PROP_TYPE_COUNT ? k_all_types[p->type] : "?");
    if (prop_type_is_number(p->type)) {
        const struct { const char* key; float v; } nums[] = {
            { "value", p->value }, { "default", p->def }, { "min", p->min }, { "max", p->max },
            { "soft_min", p->soft_min }, { "soft_max", p->soft_max },
        };
        for (int i = 0; i < 6; i++) {
            jw_key(w, nums[i].key);
            mcp_jw_num(w, nums[i].v);
        }
    }
    if (p->desc[0]) jw_kstr(w, "description", p->desc);
    jw_obj_end(w);
}

static void write_owner(JsonWriter* w, const Scene* s, int obj, const char* bone) {
    jw_arr_begin(w);
    for (int i = 0; i < s->rig.prop_count; i++) {
        const CustomProp* p = &s->rig.props[i];
        if (p->object == obj && !p->group[0] && strcmp(p->bone, bone) == 0) write_prop(w, p);
    }
    jw_arr_end(w);
}

int mcp_t_get_custom_props(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1;
    const char* bone = "";
    if (!arg_owner(c, &obj, &bone)) return MCP_DONE;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    if (bone[0]) jw_kstr(&w, "bone", bone);
    jw_key(&w, "properties");
    write_owner(&w, s, obj, bone);
    const Armature* a = s->objects[obj].type == OBJ_ARMATURE ? object_armature_c(s, &s->objects[obj]) : NULL;
    if (a && !bone[0]) {
        jw_key(&w, "bones");
        jw_obj_begin(&w);
        for (int b = 0; b < a->bone_count; b++) {
            int one = -1;
            if (!rig_props_of(s, obj, a->bones[b].name, &one, 1)) continue;
            jw_key(&w, a->bones[b].name);
            write_owner(&w, s, obj, a->bones[b].name);
        }
        jw_obj_end(&w);
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- Checking ------------------------------------------------------------------------------------------------------------

static bool number_value(McpCall* c, const JsonValue* v, int type, const char* at, const char* key, double* out) {
    if (type == PROP_BOOL && (v->type == JSON_TRUE || v->type == JSON_FALSE)) {
        *out = v->type == JSON_TRUE;
        return true;
    }
    if (v->type != JSON_NUMBER || !(fabs(v->num) <= PROPS_VALUE_MAX)) {
        mcp_fail(c, "%s.%s must be a number (within +-%g)%s: nothing changed", at, key, PROPS_VALUE_MAX,
                 type == PROP_BOOL ? ", true or false" : "");
        return false;
    }
    if (type == PROP_INT && v->num != floor(v->num)) {
        mcp_fail(c, "%s.%s: an int property takes whole numbers: nothing changed", at, key);
        return false;
    }
    if (type == PROP_BOOL && v->num != 0.0 && v->num != 1.0) {
        mcp_fail(c, "%s.%s: a bool property takes true, false, 0 or 1: nothing changed", at, key);
        return false;
    }
    *out = v->num;
    return true;
}

static bool name_check(McpCall* c, const char* name, const char* at) {
    size_t len = name ? strlen(name) : 0;
    if (!len || len > PROPS_NAME_MAX || strchr(name, '"') || strchr(name, '\\')) {
        mcp_fail(c, "%s.name is a name of 1 to %d bytes, without quotes or backslashes: nothing changed", at, PROPS_NAME_MAX);
        return false;
    }
    if (rig_prop_name_reserved(name)) {
        mcp_fail(c, "%s.name \"%s\" is reserved by the program (con<number>, key_blocks[...], line breaks, muscle values): "
                    "use another name: nothing changed", at, name);
        return false;
    }
    return true;
}

// The fields of an entry over n (a new property's defaults, or the property's own numbers). False after mcp_fail.
static bool entry_nums(McpCall* c, const JsonValue* entry, bool adding, PropNums* n, const char* at) {
    static const char* const keys[] = { "value", "default", "min", "max", "soft_min", "soft_max" };
    for (uint32_t i = 0; i < entry->count; i++) {
        const char* key = entry->members[i].key;
        bool known = !strcmp(key, "name") || !strcmp(key, "description") || (adding && !strcmp(key, "type"));
        for (int k = 0; k < 6; k++) known = known || !strcmp(key, keys[k]);
        if (!known) {
            mcp_fail(c, strcmp(key, "type") == 0
                            ? "%s: the type of a property does not change (\"%s\"): remove it and add another: nothing changed"
                            : "%s has an unknown field \"%.40s\" (fields: name, value, default, min, max, soft_min, soft_max, "
                              "description; type only in add): nothing changed",
                     at, key);
            return false;
        }
    }
    double* slot[6] = { &n->value, &n->def, &n->min, &n->max, &n->soft_min, &n->soft_max };
    bool has[6] = { false };
    for (int k = 0; k < 6; k++) {
        const JsonValue* v = json_get(entry, keys[k]);
        if (!v) continue;
        if (n->type == PROP_BOOL && k >= 2) {
            mcp_fail(c, "%s.%s: a bool property has no limits: nothing changed", at, keys[k]);
            return false;
        }
        if (!number_value(c, v, n->type, at, keys[k], slot[k])) return false;
        has[k] = true;
    }
    if (n->min > n->max) {
        mcp_fail(c, "%s: min (%g) is above max (%g): nothing changed", at, n->min, n->max);
        return false;
    }
    if (adding) {
        // the slider takes the limits given; a value not given is the default (or the nearest limit)
        if (has[2] && !has[4]) n->soft_min = n->min;
        if (has[3] && !has[5]) n->soft_max = n->max;
        if (!has[0]) n->value = has[1] ? n->def : n->value < n->min ? n->min : n->value > n->max ? n->max : n->value;
        if (!has[1]) n->def = n->value;
    }
    if (n->value < n->min || n->value > n->max) {
        mcp_fail(c, "%s.value %g is outside the property's limits, %g to %g: give a value inside or change min/max: nothing changed",
                 at, n->value, n->min, n->max);
        return false;
    }
    if (has[1] && (n->def < n->min || n->def > n->max)) {
        mcp_fail(c, "%s.default %g is outside the limits, %g to %g: nothing changed", at, n->def, n->min, n->max);
        return false;
    }
    if (n->def < n->min) n->def = n->min;
    if (n->def > n->max) n->def = n->max;
    if (n->soft_min < n->min) n->soft_min = n->min;
    if (n->soft_max > n->max) n->soft_max = n->max;
    if (n->soft_max < n->soft_min) n->soft_max = n->soft_min;
    const JsonValue* dv = json_get(entry, "description");
    if (dv && (dv->type != JSON_STRING || strlen(dv->str) >= TL_PROP_DESC_LEN)) {
        mcp_fail(c, "%s.description is a text of at most %d bytes: nothing changed", at, TL_PROP_DESC_LEN - 1);
        return false;
    }
    n->desc = dv ? dv->str : NULL;
    return true;
}

static void nums_default(PropNums* n, int type) { // Blender's, as rig_prop_add's
    *n = (PropNums){ type, 1.0, 1.0, -10000.0, 10000.0, 0.0, type == PROP_INT ? 10.0 : 1.0, NULL };
    if (type == PROP_BOOL) n->min = 0.0, n->max = 1.0;
}

static void nums_read(PropNums* n, const CustomProp* p) {
    *n = (PropNums){ p->type, p->value, p->def, p->min, p->max, p->soft_min, p->soft_max, NULL };
}

static void nums_write(CustomProp* p, const PropNums* n) {
    p->value = (float)n->value;
    p->def = (float)n->def;
    p->min = (float)n->min;
    p->max = (float)n->max;
    p->soft_min = (float)n->soft_min;
    p->soft_max = (float)n->soft_max;
    if (n->desc) snprintf(p->desc, sizeof p->desc, "%s", n->desc);
}

// A driver that writes the property or reads it (its label into out). False when none does.
static bool prop_driver(const Scene* s, int obj, const char* bone, const char* name, char* out, int cap) {
    for (int d = 0; d < s->rig.driver_count; d++) {
        const Driver* r = &s->rig.drivers[d];
        bool uses = r->object == obj && r->channel == CH_PROP && !strcmp(r->bone, bone) && !strcmp(r->prop, name);
        for (int v = 0; !uses && v < r->var_count; v++) {
            const DriverVar* var = &r->vars[v];
            const DriverTarget* t = &var->t[0];
            uses = var->type == DVAR_SINGLE_PROP && t->object == obj && t->channel == CH_PROP && !strcmp(t->bone, bone) &&
                   !strcmp(t->prop, name);
        }
        if (uses) {
            rig_channel_label(s, r->object, r->bone, r->channel, r->prop, out, cap);
            return true;
        }
    }
    return false;
}

static bool prop_animated(const Scene* s, int obj, const char* bone, const char* name) {
    for (int l = 0; l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
        const Action* a = scene_action_c(s, s->objects[obj].layer_action[l]);
        if (a && action_find_curve_c(a, bone, CH_PROP, name)) return true;
    }
    return false;
}

// The whole call checked before anything changes. False after mcp_fail.
static bool props_check(McpCall* c, int obj, const char* bone) {
    Scene* s = c->host->scene;
    const JsonValue* rv = mcp_arg(c, "remove");
    const JsonValue* sv = mcp_arg(c, "set");
    const JsonValue* av = mcp_arg(c, "add");
    if (!rv && !sv && !av) {
        mcp_fail(c, "give add, set or remove (get_custom_props reads the properties)");
        return false;
    }
    if ((rv && (rv->type != JSON_ARRAY || rv->count > PROPS_MAX_ENTRIES)) ||
        (sv && (sv->type != JSON_OBJECT || sv->count > PROPS_MAX_ENTRIES)) ||
        (av && (av->type != JSON_ARRAY || av->count > PROPS_MAX_ENTRIES))) {
        mcp_fail(c, "\"remove\" is a list of names, \"set\" an object {name: {fields}} and \"add\" a list of {name, type, "
                    "fields}, at most %d each: nothing changed", PROPS_MAX_ENTRIES);
        return false;
    }
    // names there are after the call, to refuse repeated ones
    const char* gone[2 * PROPS_MAX_ENTRIES]; // removed or renamed away
    const char* come[2 * PROPS_MAX_ENTRIES]; // renamed to or added
    int ngone = 0, ncome = 0;
    char list[600];
    owner_prop_names(s, obj, bone, list, sizeof list);
    for (uint32_t i = 0; rv && i < rv->count; i++) {
        const char* name = rv->items[i].type == JSON_STRING ? rv->items[i].str : "";
        if (rig_prop_find(s, obj, bone, name) < 0) {
            mcp_fail(c, "remove[%u]: no property \"%.47s\" here. Its properties: %s: nothing changed", i, name, list);
            return false;
        }
        char label[200];
        if (prop_driver(s, obj, bone, name, label, sizeof label)) {
            mcp_fail(c, "remove[%u]: a driver uses \"%.47s\" (the driver of %s): remove or change it first (drivers; get_drivers "
                        "lists them): nothing changed", i, name, label);
            return false;
        }
        for (int k = 0; k < ngone; k++)
            if (!strcmp(gone[k], name)) {
                mcp_fail(c, "remove names \"%.47s\" twice: nothing changed", name);
                return false;
            }
        gone[ngone++] = name;
    }
    int removed = ngone;
    for (uint32_t i = 0; sv && i < sv->count; i++) {
        const char* name = sv->members[i].key;
        const JsonValue* entry = &sv->members[i].value;
        char at[80];
        snprintf(at, sizeof at, "set.\"%.47s\"", name);
        int p = rig_prop_find(s, obj, bone, name);
        bool leaving = false;
        for (int k = 0; k < removed; k++) leaving = leaving || !strcmp(gone[k], name);
        if (p < 0 || leaving) {
            mcp_fail(c, "%s: no property of this name here (or it is in remove). Its properties: %s: nothing changed", at, list);
            return false;
        }
        if (entry->type != JSON_OBJECT) {
            mcp_fail(c, "%s must be an object with the fields to change: nothing changed", at);
            return false;
        }
        if (!prop_type_is_number(s->rig.props[p].type)) {
            mcp_fail(c, "%s is a %s from an imported file: these tools only list and remove it: nothing changed", at,
                     k_all_types[s->rig.props[p].type]);
            return false;
        }
        PropNums n;
        nums_read(&n, &s->rig.props[p]);
        if (!entry_nums(c, entry, false, &n, at)) return false;
        const JsonValue* nv = json_get(entry, "name");
        if (nv && !(nv->type == JSON_STRING && !strcmp(nv->str, name))) {
            if (!name_check(c, nv->type == JSON_STRING ? nv->str : "", at)) return false;
            if (rig_prop_find(s, obj, bone, nv->str) >= 0) {
                mcp_fail(c, "%s.name: there is already a property \"%s\": nothing changed", at, nv->str);
                return false;
            }
            for (int k = 0; k < ncome; k++)
                if (!strcmp(come[k], nv->str)) {
                    mcp_fail(c, "%s.name: \"%s\" is given twice: nothing changed", at, nv->str);
                    return false;
                }
            come[ncome++] = nv->str;
            gone[ngone++] = name;
        }
    }
    for (uint32_t i = 0; av && i < av->count; i++) {
        const JsonValue* entry = &av->items[i];
        char at[32];
        snprintf(at, sizeof at, "add[%u]", i);
        const char* name = json_get_str(entry, "name", "");
        if (entry->type != JSON_OBJECT || !name_check(c, name, at)) {
            if (!c->error) mcp_fail(c, "%s must be {name, type, value, min, max...}: nothing changed", at);
            return false;
        }
        const JsonValue* tv = json_get(entry, "type");
        int type = tv ? -1 : PROP_FLOAT;
        for (int k = 0; tv && tv->type == JSON_STRING && k < PROP_NUMBER_TYPES; k++)
            if (!strcmp(tv->str, k_types[k])) type = k;
        if (type < 0) {
            mcp_fail(c, "%s.type is float, int or bool: nothing changed", at);
            return false;
        }
        bool taken = rig_prop_find(s, obj, bone, name) >= 0;
        for (int k = 0; k < ngone; k++)
            if (!strcmp(gone[k], name)) taken = false;
        for (int k = 0; k < ncome; k++) taken = taken || !strcmp(come[k], name);
        if (taken) {
            mcp_fail(c, "%s.name: there is already a property \"%s\": change it with set, or use another name: nothing changed", at,
                     name);
            return false;
        }
        PropNums n;
        nums_default(&n, type);
        if (!entry_nums(c, entry, true, &n, at)) return false;
        come[ncome++] = name;
    }
    return true;
}

// The checked call on the scene. False: no memory.
static bool props_write(McpCall* c, int obj, const char* bone) {
    Scene* s = c->host->scene;
    const JsonValue* rv = mcp_arg(c, "remove");
    const JsonValue* sv = mcp_arg(c, "set");
    const JsonValue* av = mcp_arg(c, "add");
    for (uint32_t i = 0; rv && i < rv->count; i++) rig_prop_remove(s, rig_prop_find(s, obj, bone, rv->items[i].str));
    // added first: the only writes that need memory, so a failure leaves no rename (and no renamed curve) behind
    int first_new = s->rig.prop_count;
    for (uint32_t i = 0; av && i < av->count; i++) {
        const JsonValue* entry = &av->items[i];
        const char* tn = json_get_str(entry, "type", "float");
        int type = !strcmp(tn, "int") ? PROP_INT : !strcmp(tn, "bool") ? PROP_BOOL : PROP_FLOAT;
        // under a name of its own until the renames of set are done
        char temp[24];
        snprintf(temp, sizeof temp, "\x1f%u", i);
        int p = rig_prop_add_in(s, obj, bone, "", temp, type);
        if (p < 0) return false;
        PropNums n;
        nums_default(&n, type);
        if (!entry_nums(c, entry, true, &n, "add")) return false;
        nums_write(&s->rig.props[p], &n);
    }
    // set names the properties by their names before the call: found all before any rename
    int at[PROPS_MAX_ENTRIES];
    for (uint32_t i = 0; sv && i < sv->count; i++) at[i] = rig_prop_find(s, obj, bone, sv->members[i].key);
    for (uint32_t i = 0; sv && i < sv->count; i++) {
        const JsonValue* entry = &sv->members[i].value;
        PropNums n;
        nums_read(&n, &s->rig.props[at[i]]);
        if (!entry_nums(c, entry, false, &n, "set")) return false;
        nums_write(&s->rig.props[at[i]], &n);
        const char* renamed = json_get_str(entry, "name", NULL);
        if (renamed && strcmp(renamed, sv->members[i].key) != 0) rig_prop_rename(s, at[i], renamed);
    }
    for (uint32_t i = 0; av && i < av->count; i++)
        snprintf(s->rig.props[first_new + (int)i].name, sizeof s->rig.props[0].name, "%s",
                 json_get_str(&av->items[i], "name", ""));
    rig_touch(s);
    return true;
}

int mcp_t_custom_props(McpCall* c) {
    Scene* s = c->host->scene;
    int obj = -1;
    const char* name = "";
    if (!arg_owner(c, &obj, &name)) return MCP_DONE;
    char bone[TL_BONE_NAME_LEN];
    snprintf(bone, sizeof bone, "%s", name);
    if (!props_check(c, obj, bone)) return MCP_DONE;
    RigData before;
    if (!rig_data_copy(&before, &s->rig)) return mcp_fail(c, "out of memory: nothing changed");
    if (!props_write(c, obj, bone)) {
        uint32_t revision = s->rig.revision;
        rig_data_free(&s->rig);
        s->rig = before;
        s->rig.revision = revision;
        rig_touch(s);
        return c->error ? MCP_DONE : mcp_fail(c, "out of memory: nothing changed");
    }
    rig_data_free(&before);
    c->changed = true;
    snprintf(c->undo_label, sizeof c->undo_label, "custom_props %.60s", s->objects[obj].name);
    mcp_scene_refresh(s);

    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "object", s->objects[obj].name);
    if (bone[0]) jw_kstr(&w, "bone", bone);
    jw_key(&w, "properties");
    write_owner(&w, s, obj, bone);
    // keys put an animated property back on the next frame change
    const JsonValue* sv = mcp_arg(c, "set");
    bool open = false;
    for (uint32_t i = 0; sv && i < sv->count; i++) {
        const char* now = json_get_str(&sv->members[i].value, "name", sv->members[i].key);
        if (!json_get(&sv->members[i].value, "value") || !prop_animated(s, obj, bone, now)) continue;
        if (!open) {
            jw_key(&w, "warnings");
            jw_arr_begin(&w);
            open = true;
        }
        char msg[220];
        snprintf(msg, sizeof msg, "\"%s\" has keys: they put its value back (change it with set_keys, channel prop:%s)", now, now);
        jw_str(&w, msg);
    }
    if (open) jw_arr_end(&w);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

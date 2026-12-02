// MCP tools of the shader node groups (G4, notas-dev/nos-grupos-pointiness-arquitetura.md): create_node_group,
// edit_node_group, get_node_group, list_node_groups, remove_node_group. The nodes inside a group are edited by the same
// code as a material's (mcp_edit_node_tree, MCP_TREE_GROUP); using a group is edit_material's / edit_world's add_nodes
// {"type": "ShaderNodeGroup", "group": name} (mcp_tools.c). The rules of mcp_tool_util.h: all or nothing, one undo step.
#include "mcp_tool_util.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platform.h"
#include "scene.h"
#include "shgroup.h"
#include "world.h"

#ifdef _MSC_VER
#define strcasecmp _stricmp
#else
#include <strings.h>
#endif

static const char* const k_types[] = { "float", "vector", "color", "shader" }; // SocketType's order

// --- The interface as the tools take it -------------------------------------------------------------------------

static bool name_ok(const char* name) {
    size_t n = name ? strlen(name) : 0;
    if (!n || n >= SHG_NAME_LEN) return false;
    for (size_t i = 0; i < n; i++)
        if ((unsigned char)name[i] < 32) return false;
    return true;
}

// The socket of one side by name (any case); -1.
static int socket_named(const ShGroup* g, bool output, const char* name) {
    for (int i = 0; name && i < (output ? g->nout : g->nin); i++)
        if (!strcasecmp((output ? g->out : g->in)[i].name, name)) return i;
    return -1;
}

static void socket_names(const ShGroup* g, bool output, char* out, size_t cap) {
    size_t n = 0;
    out[0] = '\0';
    for (int i = 0; i < (output ? g->nout : g->nin) && n + 1 < cap; i++) {
        int w = snprintf(out + n, cap - n, "%s%s", i ? ", " : "", (output ? g->out : g->in)[i].name);
        if (w < 0) break;
        n += (size_t)w;
    }
    if (!out[0]) snprintf(out, cap, "none");
}

// "type", "default", "min", "max" of v over k (a new type without a default takes Blender's). False with why.
static bool socket_fields(const JsonValue* v, ShGroupSocket* k, bool need_type, char* why, size_t cap) {
    const JsonValue* type = json_get(v, "type");
    if (!type && need_type) {
        snprintf(why, cap, "socket \"%s\" needs \"type\": float, vector, color or shader", k->name);
        return false;
    }
    if (type) {
        int t = -1;
        for (int i = 0; i < 4; i++)
            if (type->type == JSON_STRING && !strcasecmp(type->str, k_types[i])) t = i;
        if (t < 0) {
            snprintf(why, cap, "socket \"%s\": \"type\" is float, vector, color or shader (a whole number or a switch: float)", k->name);
            return false;
        }
        if (need_type || t != k->type) {
            char name[SHG_NAME_LEN], ident[SHG_IDENT_LEN];
            snprintf(name, sizeof name, "%s", k->name);
            snprintf(ident, sizeof ident, "%s", k->ident);
            shgroup_socket_init(k, name, t);
            snprintf(k->ident, sizeof k->ident, "%s", ident);
        }
    }
    const JsonValue* def = json_get(v, "default");
    if (def) {
        int comps = k->type == SOCK_FLOAT ? 1 : k->type == SOCK_VECTOR ? 3 : 4;
        bool ok = k->type != SOCK_SHADER;
        if (ok && def->type == JSON_NUMBER) {
            for (int i = 0; i < (comps > 3 ? 3 : comps); i++) k->def[i] = (float)def->num;
            if (comps == 4) k->def[3] = 1.0f;
        } else if (ok) {
            ok = def->type == JSON_ARRAY && comps > 1 && def->count >= 3 && def->count <= (uint32_t)comps;
            for (uint32_t i = 0; ok && i < def->count; i++) ok = def->items[i].type == JSON_NUMBER;
            for (uint32_t i = 0; ok && i < def->count; i++) k->def[i] = (float)def->items[i].num;
            if (ok && comps == 4 && def->count == 3) k->def[3] = 1.0f;
        }
        for (int i = 0; ok && i < 4; i++) ok = isfinite(k->def[i]);
        if (!ok) {
            snprintf(why, cap, "socket \"%s\": \"default\" is a number for a float, [x,y,z] for a vector, [r,g,b] or [r,g,b,a] for a "
                               "color; a shader has none", k->name);
            return false;
        }
    }
    for (int m = 0; m < 2; m++) {
        const JsonValue* x = json_get(v, m ? "max" : "min");
        if (!x) continue;
        if (x->type != JSON_NUMBER || !isfinite((float)x->num) || k->type == SOCK_SHADER) {
            snprintf(why, cap, "socket \"%s\": \"min\" and \"max\" are numbers (a shader has none)", k->name);
            return false;
        }
        *(m ? &k->max : &k->min) = (float)x->num;
    }
    if (k->min > k->max) {
        snprintf(why, cap, "socket \"%s\": \"min\" is over \"max\"", k->name);
        return false;
    }
    return true;
}

static bool keys_of(const JsonValue* v, const char* const* keys, int n, const char* what, char* why, size_t cap) {
    if (!v || v->type != JSON_OBJECT) {
        snprintf(why, cap, "%s is an object", what);
        return false;
    }
    for (uint32_t i = 0; i < v->count; i++) {
        bool known = false;
        for (int k = 0; k < n; k++) known |= strcmp(v->members[i].key, keys[k]) == 0;
        if (!known) {
            size_t at = (size_t)snprintf(why, cap, "%s has no \"%s\"; it takes:", what, v->members[i].key);
            for (int k = 0; k < n && at < cap; k++) at += (size_t)snprintf(why + at, cap - at, " %s", keys[k]);
            return false;
        }
    }
    return true;
}

// A side of create_node_group's interface into out[*count]. False with why.
static bool read_side(const JsonValue* list, bool output, ShGroupSocket* out, int* count, char* why, size_t cap) {
    static const char* const keys[] = { "name", "type", "default", "min", "max" };
    const char* side = output ? "outputs" : "inputs";
    *count = 0;
    if (!list) return true;
    if (list->type != JSON_ARRAY || list->count > SHG_MAX_OUT) {
        snprintf(why, cap, "\"%s\" is a list of at most %d sockets {name, type, default, min, max}", side, SHG_MAX_OUT);
        return false;
    }
    for (uint32_t i = 0; i < list->count; i++) {
        const JsonValue* v = &list->items[i];
        if (!keys_of(v, keys, 5, "a socket", why, cap)) return false;
        const char* name = json_get_str(v, "name", NULL);
        if (!name_ok(name)) {
            snprintf(why, cap, "%s[%u] needs \"name\" (1 to %d bytes)", side, i, SHG_NAME_LEN - 1);
            return false;
        }
        for (int k = 0; k < *count; k++)
            if (!strcasecmp(out[k].name, name)) {
                snprintf(why, cap, "the socket name \"%s\" is twice in \"%s\": links go by name, give each its own", name, side);
                return false;
            }
        ShGroupSocket* k = &out[*count];
        shgroup_socket_init(k, name, SOCK_FLOAT);
        if (!socket_fields(v, k, true, why, cap)) return false;
        (*count)++;
    }
    return true;
}

// One entry of edit_node_group's "interface". False with why (the caller puts everything back).
static bool iface_op(Scene* s, ShGroup* g, const JsonValue* v, char* why, size_t cap) {
    static const char* const keys[] = { "op", "side", "name", "new_name", "type", "default", "min", "max", "index" };
    if (!keys_of(v, keys, 9, "an \"interface\" entry", why, cap)) return false;
    const char* op = json_get_str(v, "op", "");
    const char* side = json_get_str(v, "side", "");
    const char* name = json_get_str(v, "name", NULL);
    bool output = !strcasecmp(side, "output");
    if (!output && strcasecmp(side, "input")) {
        snprintf(why, cap, "an \"interface\" entry needs \"side\": \"input\" or \"output\"");
        return false;
    }
    if (!name_ok(name)) {
        snprintf(why, cap, "an \"interface\" entry needs \"name\" (the socket's)");
        return false;
    }
    int count = output ? g->nout : g->nin;
    int at = socket_named(g, output, name);
    const JsonValue* index = json_get(v, "index");
    int to = index && index->type == JSON_NUMBER ? (int)index->num : -1;
    if (!strcasecmp(op, "add")) {
        if (at >= 0) {
            snprintf(why, cap, "%s already has the %s \"%s\" (op set changes it)", g->name, side, name);
            return false;
        }
        if (count >= SHG_MAX_OUT) {
            snprintf(why, cap, "a group takes at most %d inputs and %d outputs: put the rest in a group inside it", SHG_MAX_IN, SHG_MAX_OUT);
            return false;
        }
        ShGroupSocket k;
        shgroup_socket_init(&k, name, SOCK_FLOAT);
        if (!socket_fields(v, &k, true, why, cap)) return false;
        if (index && (to < 0 || to > count)) {
            snprintf(why, cap, "\"index\" is 0 to %d", count);
            return false;
        }
        int added = shgroup_iface_add(s, g, output, &k);
        if (added < 0 || (index && !shgroup_iface_move(s, g, output, added, to))) {
            snprintf(why, cap, "the socket \"%s\" could not be added", name);
            return false;
        }
        return true;
    }
    if (at < 0) {
        char names[600];
        socket_names(g, output, names, sizeof names);
        snprintf(why, cap, "%s has no %s \"%s\"; its %ss: %s", g->name, side, name, side, names);
        return false;
    }
    if (!strcasecmp(op, "remove")) return shgroup_iface_remove(s, g, output, at);
    if (!strcasecmp(op, "move")) {
        if (to < 0 || to >= count) {
            snprintf(why, cap, "op move needs \"index\", 0 to %d", count - 1);
            return false;
        }
        return shgroup_iface_move(s, g, output, at, to);
    }
    if (!strcasecmp(op, "set")) {
        ShGroupSocket k = (output ? g->out : g->in)[at];
        const JsonValue* nn = json_get(v, "new_name");
        if (nn) {
            if (nn->type != JSON_STRING || !name_ok(nn->str) || (socket_named(g, output, nn->str) >= 0 && socket_named(g, output, nn->str) != at)) {
                snprintf(why, cap, "\"new_name\" is a name no other %s of %s has", side, g->name);
                return false;
            }
            snprintf(k.name, sizeof k.name, "%s", nn->str);
        }
        if (!socket_fields(v, &k, false, why, cap)) return false;
        return shgroup_iface_set(s, g, output, at, &k);
    }
    snprintf(why, cap, "\"op\" is add, remove, set or move");
    return false;
}

// --- Reading ----------------------------------------------------------------------------------------------------

static int find_group(const Scene* s, const char* name) {
    if (!name) return -1;
    int i = shgroup_find(s, name);
    for (int k = 0; i < 0 && k < shgroup_count(s); k++)
        if (!strcasecmp(shgroup_at(s, k)->name, name)) i = k;
    return i;
}

static int need_group(McpCall* c, Scene* s) {
    const char* name = mcp_arg_str(c, "group", NULL);
    int gi = find_group(s, name);
    if (gi < 0) mcp_fail(c, "no node group \"%s\" (list_node_groups has the names; create_node_group makes one)", name ? name : "");
    return gi;
}

static bool tree_uses(const NodeTree* t, const ShGroup* g) { // with an instance of g itself
    for (int i = 0; t && i < t->node_count; i++)
        if (t->nodes[i].type == shgroup_node_type(g, SHG_ROLE_INSTANCE)) return true;
    return false;
}

// "users": the materials, the World and the groups with an instance of g.
static void write_users(JsonWriter* w, const Scene* s, const ShGroup* g) {
    jw_key(w, "users");
    jw_obj_begin(w);
    jw_key(w, "materials");
    jw_arr_begin(w);
    for (int i = 0; i < s->material_count; i++)
        if (tree_uses(s->materials[i].tree, g)) jw_str(w, s->materials[i].name);
    jw_arr_end(w);
    jw_kbool(w, "world", tree_uses(s->world.tree, g));
    jw_key(w, "groups");
    jw_arr_begin(w);
    for (int i = 0; i < shgroup_count(s); i++)
        if (shgroup_at(s, i) != g && tree_uses(shgroup_at(s, i)->tree, g)) jw_str(w, shgroup_at(s, i)->name);
    jw_arr_end(w);
    jw_obj_end(w);
}

static void write_side(JsonWriter* w, const ShGroup* g, bool output) {
    jw_key(w, output ? "outputs" : "inputs");
    jw_arr_begin(w);
    for (int i = 0; i < (output ? g->nout : g->nin); i++) {
        const ShGroupSocket* k = &(output ? g->out : g->in)[i];
        jw_obj_begin(w);
        jw_kstr(w, "name", k->name);
        jw_kstr(w, "type", k_types[k->type <= SOCK_SHADER ? k->type : 0]);
        if (k->type == SOCK_FLOAT) {
            jw_key(w, "default");
            mcp_jw_num(w, k->def[0]);
        } else if (k->type != SOCK_SHADER) {
            jw_key(w, "default");
            jw_arr_begin(w);
            for (int c = 0; c < (k->type == SOCK_COLOR ? 4 : 3); c++) mcp_jw_num(w, k->def[c]);
            jw_arr_end(w);
        }
        if (k->type != SOCK_SHADER && (k->min != -10000.0f || k->max != 10000.0f)) {
            jw_key(w, "min");
            mcp_jw_num(w, k->min);
            jw_key(w, "max");
            mcp_jw_num(w, k->max);
        }
        jw_obj_end(w);
    }
    jw_arr_end(w);
}

static int t_get_node_group(McpCall* c) {
    Scene* s = c->host->scene;
    int gi = need_group(c, s);
    if (gi < 0) return MCP_DONE;
    const ShGroup* g = shgroup_at(s, gi);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_kstr(&w, "group", g->name);
    write_side(&w, g, false);
    write_side(&w, g, true);
    write_users(&w, s, g);
    if (!mcp_jw_node_tree(&w, g->tree, mcp_arg_bool(c, "all_inputs", false))) {
        jw_free(&w);
        return mcp_fail(c, "out of memory");
    }
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

static int t_list_node_groups(McpCall* c) {
    Scene* s = c->host->scene;
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    jw_key(&w, "groups");
    jw_arr_begin(&w);
    for (int i = 0; i < shgroup_count(s); i++) {
        const ShGroup* g = shgroup_at(s, i);
        jw_obj_begin(&w);
        jw_kstr(&w, "name", g->name);
        for (int side = 0; side < 2; side++) {
            jw_key(&w, side ? "outputs" : "inputs");
            jw_arr_begin(&w);
            for (int k = 0; k < (side ? g->nout : g->nin); k++) jw_str(&w, (side ? g->out : g->in)[k].name);
            jw_arr_end(&w);
        }
        jw_kint(&w, "nodes", g->tree->node_count);
        write_users(&w, s, g);
        jw_obj_end(&w);
    }
    jw_arr_end(&w);
    jw_obj_end(&w);
    mcp_put_json(c, &w);
    return MCP_DONE;
}

// --- Creating, editing, removing --------------------------------------------------------------------------------

static int t_create_node_group(McpCall* c) {
    Scene* s = c->host->scene;
    static const char* const keys[] = { "name", "inputs", "outputs" };
    char why[600];
    if (!keys_of(c->args, keys, 3, "create_node_group", why, sizeof why))
        return mcp_fail(c, "%s (the nodes inside: edit_node_group)", why);
    const char* name = mcp_arg_str(c, "name", NULL);
    if (!name_ok(name)) return mcp_fail(c, "\"name\" is required (1 to %d bytes), e.g. NG_Wear", SHG_NAME_LEN - 1);
    int have = find_group(s, name);
    if (have >= 0)
        return mcp_fail(c, "the node group \"%s\" already exists: edit_node_group changes it, or give another name",
                        shgroup_at(s, have)->name);
    ShGroupSocket side[2][SHG_MAX_OUT];
    int count[2];
    for (int k = 0; k < 2; k++)
        if (!read_side(mcp_arg(c, k ? "outputs" : "inputs"), k == 1, side[k], &count[k], why, sizeof why))
            return mcp_fail(c, "%s", why);
    int gi = shgroup_new(s, name);
    ShGroup* g = shgroup_at(s, gi);
    if (!g) return mcp_fail(c, "out of memory: nothing was changed");
    for (int k = 0; k < 2; k++)
        for (int i = 0; i < count[k]; i++) shgroup_iface_add(s, g, k == 1, &side[k][i]);
    c->changed = true;
    mcp_printf(c, "created the node group \"%s\" (%d inputs, %d outputs) with its \"Group Input\" and \"Group Output\" nodes; "
                  "edit_node_group fills it; use it with edit_material add_nodes {\"type\":\"ShaderNodeGroup\",\"group\":\"%s\"}",
               g->name, g->nin, g->nout, g->name);
    return MCP_DONE;
}

// Everything an edit of a group can touch: the groups, and the trees its interface remaps.
typedef struct Snap {
    void* groups;
    void** trees; // the materials', then the World's (NULL: no tree)
    int count;
} Snap;

static void snap_free(Snap* p) {
    shgroups_pack_free(p->groups);
    for (int i = 0; p->trees && i < p->count; i++) free(p->trees[i]);
    free(p->trees);
    memset(p, 0, sizeof *p);
}

static bool snap_take(Snap* p, const Scene* s) {
    memset(p, 0, sizeof *p);
    bool ok = false;
    p->groups = shgroups_pack(s, &ok);
    p->count = s->material_count + 1;
    p->trees = calloc((size_t)p->count, sizeof *p->trees);
    ok = ok && p->trees;
    for (int i = 0; ok && i < p->count; i++) {
        const NodeTree* t = i < s->material_count ? s->materials[i].tree : s->world.tree;
        if (t) ok = (p->trees[i] = nodetree_pack(t)) != NULL;
    }
    if (!ok) snap_free(p);
    return ok;
}

static void snap_restore(const Snap* p, Scene* s) {
    shgroups_unpack(s, p->groups); // the same uids: the trees' node types stay good
    for (int i = 0; i < p->count; i++) {
        NodeTree* t = i < s->material_count ? s->materials[i].tree : s->world.tree;
        if (t && p->trees[i]) nodetree_unpack(p->trees[i], t);
    }
}

// The trees that use g still take it and compile it. False with why.
static bool users_still_good(const Scene* s, const ShGroup* g, char* why, size_t cap) {
    for (int i = 0; i <= s->material_count; i++) {
        bool world = i == s->material_count;
        const NodeTree* t = world ? s->world.tree : s->materials[i].tree;
        const ShGroup* used[256];
        int n = t ? shgroup_used(t, used, 256) : 0;
        bool uses = false;
        for (int k = 0; k < n; k++) uses |= used[k] == g;
        if (!uses) continue;
        for (int k = 0; k < t->node_count; k++) {
            int type = t->nodes[k].type;
            if (shgroup_type_role(type) != SHG_ROLE_INSTANCE) continue;
            if (world ? !node_type_in_world(type) : !node_type_in_material(type)) {
                if (world)
                    snprintf(why, cap, "the World uses %s (directly or through another group) and takes only World nodes (no BSDFs, "
                                       "no Material Output): put those in another group for the materials", g->name);
                else
                    snprintf(why, cap, "the material \"%s\" uses %s and takes no World nodes (Background, World Output)",
                             s->materials[i].name, g->name);
                return false;
            }
        }
        NodeTree* flat = NULL;
        char err[200] = "";
        if (!shgroup_flatten(t, &flat, err, sizeof err)) {
            snprintf(why, cap, "%s%s%s would no longer compile with this group: %s (a material takes %d nodes and %d links with the "
                               "groups expanded, %d levels of groups)", world ? "the World" : "the material \"",
                     world ? "" : s->materials[i].name, world ? "" : "\"", err, NT_MAX_NODES, NT_MAX_LINKS, SHG_MAX_DEPTH);
            return false;
        }
        free(flat);
    }
    return true;
}

static int t_edit_node_group(McpCall* c) {
    Scene* s = c->host->scene;
    static const char* const keys[] = { "group",  "rename", "interface", "add_nodes", "inputs",    "props",   "links",
                                        "unlinks", "remove_nodes",       "value",     "ramp",      "curves",  "attribute",
                                        "sun_object" };
    enum { NKEYS = sizeof keys / sizeof keys[0], FIRST_TREE_KEY = 3 };
    char why[800];
    if (!keys_of(c->args, keys, NKEYS, "edit_node_group", why, sizeof why)) return mcp_fail(c, "%s: nothing was changed", why);
    int gi = need_group(c, s);
    if (gi < 0) return MCP_DONE;
    ShGroup* g = shgroup_at(s, gi);
    const JsonValue* iface = mcp_arg(c, "interface");
    const JsonValue* rename = mcp_arg(c, "rename");
    if (iface && (iface->type != JSON_ARRAY || iface->count > 64))
        return mcp_fail(c, "\"interface\" is a list of up to 64 {op, side, name, ...}: nothing was changed");
    bool tree = false;
    for (int k = FIRST_TREE_KEY; k < NKEYS; k++) tree |= mcp_arg(c, keys[k]) != NULL;
    if (!tree && !rename && !(iface && iface->count))
        return mcp_fail(c, "nothing to change: give interface, rename, add_nodes, inputs, props, links, unlinks, remove_nodes or node data");
    if (rename) {
        int other = rename->type == JSON_STRING ? find_group(s, rename->str) : -1;
        if (rename->type != JSON_STRING || !name_ok(rename->str)) return mcp_fail(c, "\"rename\" is the new name: nothing was changed");
        if (other >= 0 && other != gi)
            return mcp_fail(c, "the node group \"%s\" already exists: give another name; nothing was changed", shgroup_at(s, other)->name);
    }
    Snap before;
    if (!snap_take(&before, s)) return mcp_fail(c, "out of memory: nothing was changed");
    why[0] = '\0';
    bool ok = true;
    if (rename) shgroup_rename(s, gi, rename->str);
    for (uint32_t i = 0; ok && iface && i < iface->count; i++) ok = iface_op(s, g, &iface->items[i], why, sizeof why);
    if (!ok) mcp_fail(c, "%s: nothing was changed", why[0] ? why : "the interface edit failed");
    if (ok && tree) ok = mcp_edit_node_tree(c, g->tree, MCP_TREE_GROUP) > 0 && !c->error;
    if (ok && !users_still_good(s, g, why, sizeof why)) {
        mcp_fail(c, "%s: nothing was changed", why);
        ok = false;
    }
    if (!ok) {
        snap_restore(&before, s);
        c->changed = false;
    } else {
        c->changed = true;
        char in[400], out[400];
        socket_names(g, false, in, sizeof in);
        socket_names(g, true, out, sizeof out);
        mcp_printf(c, "%s%s (inputs: %s; outputs: %s)", tree ? "; " : "edited ", g->name, in, out);
    }
    snap_free(&before);
    return MCP_DONE;
}

static int t_remove_node_group(McpCall* c) {
    Scene* s = c->host->scene;
    int gi = need_group(c, s);
    if (gi < 0) return MCP_DONE;
    const ShGroup* g = shgroup_at(s, gi);
    bool force = mcp_arg_bool(c, "force", false);
    int users = shgroup_users(s, gi);
    if (users && !force) {
        char list[500];
        size_t n = 0;
        list[0] = '\0';
        for (int i = 0; i < s->material_count && n + 80 < sizeof list; i++)
            if (tree_uses(s->materials[i].tree, g)) n += (size_t)snprintf(list + n, sizeof list - n, " material %s,", s->materials[i].name);
        if (tree_uses(s->world.tree, g)) n += (size_t)snprintf(list + n, sizeof list - n, " the World,");
        for (int i = 0; i < shgroup_count(s) && n + 80 < sizeof list; i++)
            if (shgroup_at(s, i) != g && tree_uses(shgroup_at(s, i)->tree, g))
                n += (size_t)snprintf(list + n, sizeof list - n, " group %s,", shgroup_at(s, i)->name);
        if (n) list[n - 1] = '\0';
        return mcp_fail(c, "%s is used by:%s. Take its nodes out first (edit_material, edit_world or edit_node_group remove_nodes) or "
                           "pass \"force\": true (every instance goes, with its links)", g->name, list);
    }
    char name[SHG_NAME_LEN];
    snprintf(name, sizeof name, "%s", g->name);
    if (!shgroup_remove(s, gi, force)) return mcp_fail(c, "%s could not be removed", name);
    c->changed = true;
    mcp_printf(c, "removed %s%s", name, users ? " and its instances" : "");
    return MCP_DONE;
}

// --- The table --------------------------------------------------------------------------------------------------

#define P_STR(n, d) "\"" n "\":{\"type\":\"string\",\"description\":\"" d "\"}"
#define P_BOOL(n, d) "\"" n "\":{\"type\":\"boolean\",\"description\":\"" d "\"}"
#define P_OBJ(n, d) "\"" n "\":{\"type\":\"object\",\"description\":\"" d "\"}"
#define P_NAMES(n, d) "\"" n "\":{\"type\":\"array\",\"items\":{\"type\":\"string\"},\"description\":\"" d "\"}"
#define P_LIST(n, d) "\"" n "\":{\"type\":\"array\",\"items\":{\"type\":\"object\"},\"description\":\"" d "\"}"

static const McpToolInfo k_nodegroup_tools[] = {
    { "create_node_group", "Create node group",
      "A shader node group (Blender's NG_*) with its interface: inputs and outputs {name, type: float|vector|color|shader, "
      "default, min, max}, at most 16 each. It starts with a Group Input and a Group Output node; edit_node_group adds the "
      "nodes. Use it in materials and the World with add_nodes {type: ShaderNodeGroup, group: name}.",
      "{\"type\":\"object\",\"properties\":{" P_STR("name", "e.g. NG_Wear") "," P_LIST("inputs", "{name, type, default, min, max}") ","
      P_LIST("outputs", "{name, type, default}") "},\"required\":[\"name\"]}",
      true, false, false, t_create_node_group },
    { "edit_node_group", "Edit node group",
      "All or nothing, one undo step; every material and World using the group changes with it. interface: ops in order "
      "{op: add|remove|set|move, side: input|output, name, new_name, type, default, min, max, index}; links and values in the "
      "materials follow their sockets. The nodes inside as edit_material (add_nodes, inputs, props, node data, unlinks, links, "
      "remove_nodes), applied after the interface: link from \\\"Group Input.Name\\\" and into \\\"Group Output.Name\\\". "
      "A group can hold other groups, never itself. rename: a new name.",
      "{\"type\":\"object\",\"properties\":{" P_STR("group", "") "," P_STR("rename", "") ","
      P_LIST("interface", "{op, side, name, new_name, type, default, min, max, index}") ","
      P_LIST("add_nodes", "as edit_material's") "," P_OBJ("inputs", "\\\"Node.Socket\\\": value") "," P_OBJ("props", "") ","
      P_OBJ("value", "") "," P_OBJ("ramp", "") "," P_OBJ("curves", "") "," P_OBJ("attribute", "") "," P_OBJ("sun_object", "") ","
      "\"links\":{\"type\":\"array\",\"items\":{\"type\":\"array\",\"items\":{\"type\":\"string\"}},\"description\":\"[from Node.Output, to Node.Input]\"},"
      P_NAMES("unlinks", "Node.Input") "," P_NAMES("remove_nodes", "node names") "},\"required\":[\"group\"]}",
      true, false, false, t_edit_node_group },
    { "get_node_group", "Get node group",
      "A node group's interface, who uses it (materials, World, groups), its nodes and links (as get_material).",
      "{\"type\":\"object\",\"properties\":{" P_STR("group", "") "," P_BOOL("all_inputs", "also inputs at their default")
      "},\"required\":[\"group\"]}",
      false, false, false, t_get_node_group },
    { "list_node_groups", "List node groups", "The shader node groups: names, sockets, node count, users.",
      "{\"type\":\"object\",\"properties\":{}}", false, false, false, t_list_node_groups },
    { "remove_node_group", "Remove node group", "Deletes a node group; refused while used unless force (which removes its instances).",
      "{\"type\":\"object\",\"properties\":{" P_STR("group", "") "," P_BOOL("force", "also remove every instance") "},\"required\":[\"group\"]}",
      true, false, true, t_remove_node_group },
};

McpToolTable mcp_tools_nodegroup_table(void) {
    return (McpToolTable){ k_nodegroup_tools, (int)(sizeof k_nodegroup_tools / sizeof k_nodegroup_tools[0]) };
}

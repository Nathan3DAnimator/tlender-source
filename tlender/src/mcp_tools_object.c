// The MCP tool on whole objects (S3, notas-dev/mcp-completo-modelagem-rig-shading.md; mcp_tool_util.h): object_op
// duplicate / join / separate / origin / apply_transform. Everything is checked before anything changes; one call is one
// undo step (the app's undo keeps the objects and every mesh). CPU data only: the mesh slots a join leaves without
// users go back through McpHost.free_mesh, which releases their GPU buffers.
#include "mcp_tool_util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mcp_mesh.h"
#include "mesh_merge.h"
#include "mesh_ops.h"
#include "object_ops.h"
#include "scene.h"
#include "sculpt.h"

#define OP_OBJECTS_MAX 256
#define SEPARATE_PARTS_MAX 256 // objects one separate may leave (each is a mesh of its own, and a part of every undo step)

enum { OOP_DUPLICATE, OOP_JOIN, OOP_SEPARATE, OOP_ORIGIN, OOP_APPLY, OOP_COUNT };
static const char* const k_ops[OOP_COUNT] = { "duplicate", "join", "separate", "origin", "apply_transform" };

// The arguments of one operation only.
static const struct {
    const char* key;
    int op;
} k_op_args[] = { { "linked", OOP_DUPLICATE }, { "into", OOP_JOIN },      { "mode", OOP_SEPARATE },
                  { "origin", OOP_ORIGIN },    { "point", OOP_ORIGIN },   { "parts", OOP_APPLY } };

typedef struct ObjList {
    int index[OP_OBJECTS_MAX];
    int n;
} ObjList;

static bool given(McpCall* c, const char* key) {
    const JsonValue* v = mcp_arg(c, key);
    return v && v->type != JSON_NULL;
}

// "objects": 1..256 names of objects there are, no repeat. False after mcp_fail.
static bool arg_objects(McpCall* c, ObjList* out) {
    const char* names[OP_OBJECTS_MAX];
    const JsonValue* v = mcp_arg(c, "objects");
    int n = mcp_arg_names(c, "objects", names, OP_OBJECTS_MAX);
    if (!n || (v && v->type == JSON_ARRAY && (size_t)n != json_len(v)))
        return mcp_fail(c, "\"objects\" is required: 1 to %d object names (a list, or one name): nothing was changed", OP_OBJECTS_MAX), false;
    out->n = 0;
    for (int k = 0; k < n; k++) {
        int i = mcp_find_object(c->host->scene, names[k]);
        if (i < 0) return mcp_fail(c, "no object named \"%.80s\" (list_objects has the names): nothing was changed", names[k]), false;
        for (int j = 0; j < out->n; j++)
            if (out->index[j] == i) return mcp_fail(c, "\"%.80s\" is twice in \"objects\": nothing was changed", names[k]), false;
        out->index[out->n++] = i;
    }
    return true;
}

static void select_these(Scene* s, const int* index, int n) {
    scene_deselect_all(s);
    for (int i = 0; i < n; i++) s->objects[index[i]].selected = true;
    if (n) s->active = index[0];
}

static bool no_multires(McpCall* c, const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (o->type != OBJ_MESH || o->mesh < 0 || !multires_levels(&s->meshes[o->mesh])) return true;
    mcp_fail(c, "\"%s\" has Multires levels: apply or delete the Multires first (set_modifier): nothing was changed", o->name);
    return false;
}

// --- The answer -------------------------------------------------------------------------------------------------------

typedef struct Warnings {
    char text[8][240];
    int n;
} Warnings;

static void warn_add(Warnings* w, const char* fmt, const char* name) {
    if (w->n < 8) snprintf(w->text[w->n++], sizeof w->text[0], fmt, name);
}

static void jw_names(JsonWriter* w, const char* key, const Scene* s, const int* index, int n) {
    jw_key(w, key);
    jw_arr_begin(w);
    for (int i = 0; i < n; i++) jw_str(w, s->objects[index[i]].name);
    jw_arr_end(w);
}

static void answer_begin(JsonWriter* w, int op, const Scene* s, const int* index, int n) {
    jw_init(w);
    jw_obj_begin(w);
    jw_kstr(w, "op", k_ops[op]);
    jw_names(w, "objects", s, index, n);
}

static void answer_end(McpCall* c, JsonWriter* w, int op, const Warnings* warn) {
    if (warn && warn->n) {
        jw_key(w, "warnings");
        jw_arr_begin(w);
        for (int i = 0; i < warn->n; i++) jw_str(w, warn->text[i]);
        jw_arr_end(w);
    }
    jw_obj_end(w);
    mcp_put_json(c, w);
    snprintf(c->undo_label, sizeof c->undo_label, "object_op %s", k_ops[op]);
}

static void done(McpCall* c) {
    c->changed = true;
    scene_evaluate(c->host->scene, -1); // not the animation: unkeyed poses and values stay
}

// --- duplicate --------------------------------------------------------------------------------------------------------

static int op_duplicate(McpCall* c, const ObjList* list) {
    Scene* s = c->host->scene;
    const JsonValue* lv = mcp_arg(c, "linked");
    if (lv && lv->type != JSON_TRUE && lv->type != JSON_FALSE && lv->type != JSON_NULL) return mcp_fail(c, "\"linked\" is true or false: nothing was changed");
    int before = s->object_count;
    select_these(s, list->index, list->n);
    int added = scene_duplicate_selected_ex(s, mcp_arg_bool(c, "linked", false));
    if (!added) return mcp_fail(c, "out of memory duplicating: nothing was changed");
    // the copies come after the others, in the scene's order of their originals: back into the order asked
    int made[OP_OBJECTS_MAX], n = 0;
    Warnings warn = { 0 };
    if (added == list->n) {
        for (int k = 0; k < list->n; k++) {
            int rank = 0;
            for (int j = 0; j < list->n; j++) rank += list->index[j] < list->index[k];
            made[n++] = before + rank;
        }
    } else {
        for (int i = before; i < s->object_count && n < OP_OBJECTS_MAX; i++) made[n++] = i;
        warn_add(&warn, "%s: some objects could not be copied (out of memory); \"objects\" has the ones made", "duplicate");
    }
    select_these(s, made, n);
    done(c);
    JsonWriter w;
    answer_begin(&w, OOP_DUPLICATE, s, made, n);
    answer_end(c, &w, OOP_DUPLICATE, &warn);
    return MCP_DONE;
}

// --- join -------------------------------------------------------------------------------------------------------------

static int op_join(McpCall* c, const ObjList* list) {
    Scene* s = c->host->scene;
    if (list->n < 2) return mcp_fail(c, "join takes 2 or more mesh objects in \"objects\" (the others go into \"into\", default the first): nothing was changed");
    for (int k = 0; k < list->n; k++) {
        const Object* o = &s->objects[list->index[k]];
        if (o->type != OBJ_MESH || o->mesh < 0)
            return mcp_fail(c, "\"%s\" is not a mesh object: join takes mesh objects only (list_objects type=MESH): nothing was changed", o->name);
        if (!no_multires(c, s, list->index[k])) return MCP_DONE;
    }
    int target = list->index[0];
    if (given(c, "into")) {
        const char* name = mcp_arg_str(c, "into", NULL);
        int i = name ? mcp_find_object(s, name) : -1;
        bool listed = false;
        for (int k = 0; k < list->n; k++) listed |= list->index[k] == i;
        if (!listed) return mcp_fail(c, "\"into\" is the name of the object that stays: one of the names in \"objects\": nothing was changed");
        target = i;
    }
    scene_update_world(s);
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[target]), &inv))
        return mcp_fail(c, "\"%s\" has a scale of zero: give it a scale (transform_objects) or choose another \"into\": nothing was changed",
                        s->objects[target].name);
    char kept[TL_NAME_LEN];
    memcpy(kept, s->objects[target].name, sizeof kept);
    char (*removed)[TL_NAME_LEN] = malloc((size_t)list->n * sizeof *removed);
    if (!removed) return mcp_fail(c, "out of memory: nothing was changed");
    Warnings warn = { 0 };
    int nremoved = 0;
    for (int k = 0; k < list->n; k++) {
        int i = list->index[k];
        if (i == target) continue;
        const Object* o = &s->objects[i];
        memcpy(removed[nremoved++], o->name, TL_NAME_LEN);
        int mods[1];
        if (mods_of_object(s, i, mods, 1) > 0) warn_add(&warn, "the modifiers of \"%s\" are gone with it (apply them first to keep their result)", o->name);
        if (o->mesh == s->objects[target].mesh) warn_add(&warn, "\"%s\" shared the mesh of the target: only the object went, no geometry was added", o->name);
        else if (s->meshes[o->mesh].sk) warn_add(&warn, "the shape keys of \"%s\" are not kept", o->name);
    }
    int active_before = s->active;
    bool* selected = malloc((size_t)(s->object_count ? s->object_count : 1) * sizeof *selected);
    if (!selected) {
        free(removed);
        return mcp_fail(c, "out of memory: nothing was changed");
    }
    for (int i = 0; i < s->object_count; i++) selected[i] = s->objects[i].selected;
    select_these(s, list->index, list->n);
    s->active = target;
    MergeJoinResult r;
    if (!scene_join_objects(s, NULL, &r)) {
        for (int i = 0; i < s->object_count; i++) s->objects[i].selected = selected[i];
        s->active = active_before;
        free(selected);
        free(removed);
        free(r.freed);
        return mcp_fail(c, "the objects could not be joined: nothing was changed");
    }
    free(selected);
    for (int i = 0; i < r.freed_count; i++) {
        if (c->host->free_mesh) c->host->free_mesh(c->host->app, r.freed[i]);
        else mesh_free(&s->meshes[r.freed[i]]);
    }
    free(r.freed);
    int stays = mcp_find_object(s, kept);
    if (stays < 0) stays = s->active;
    select_these(s, &stays, 1);
    done(c);
    int mi = s->objects[stays].mesh;
    const Mesh* m = &s->meshes[mi];
    JsonWriter w;
    answer_begin(&w, OOP_JOIN, s, &stays, 1);
    jw_key(&w, "removed");
    jw_arr_begin(&w);
    for (int i = 0; i < nremoved; i++) jw_str(&w, removed[i]);
    jw_arr_end(&w);
    jw_kint(&w, "vertices", m->vert_count);
    jw_kint(&w, "faces", m->face_count);
    jw_kint(&w, "topo", m->topo_stamp);
    mcp_jw_shared_with(&w, s, mi, stays);
    answer_end(c, &w, OOP_JOIN, &warn);
    free(removed);
    return MCP_DONE;
}

// --- separate ---------------------------------------------------------------------------------------------------------

static int op_separate(McpCall* c, const ObjList* list) {
    Scene* s = c->host->scene;
    static const char* const modes[] = { "selected", "material", "loose" };
    const char* ms = mcp_arg_str(c, "mode", "");
    int mode = -1;
    for (int k = 0; k < 3; k++)
        if (strcmp(ms, modes[k]) == 0) mode = k == 0 ? SEPARATE_SELECTED : k == 1 ? SEPARATE_MATERIAL : SEPARATE_LOOSE;
    if (mode < 0)
        return mcp_fail(c, "separate needs \"mode\": selected (the selected faces: mesh_select first), material (one object per slot) or loose (one per "
                           "connected piece): nothing was changed");
    // every object checked and counted before the first is split
    uint32_t total = 0;
    for (int k = 0; k < list->n; k++) {
        int i = list->index[k];
        const Object* o = &s->objects[i];
        if (o->type != OBJ_MESH || o->mesh < 0) return mcp_fail(c, "\"%s\" is not a mesh object (list_objects type=MESH): nothing was changed", o->name);
        if (!no_multires(c, s, i)) return MCP_DONE;
        const Mesh* m = &s->meshes[o->mesh];
        if (m->refcount > 1)
            return mcp_fail(c, "the mesh of \"%s\" is shared with other objects (linked duplicates): separate would cut them too. Make an own copy "
                               "(object_op duplicate without linked, delete_objects the original): nothing was changed",
                            o->name);
        uint32_t* part = malloc(sizeof *part * ((size_t)m->face_count + 1));
        if (!part) return mcp_fail(c, "out of memory: nothing was changed");
        uint32_t parts = mesh_separate_parts(m, mode, part);
        bool all = mode == SEPARATE_SELECTED && parts == 1;
        free(part);
        if (parts < 2) {
            if (mode == SEPARATE_SELECTED)
                return mcp_fail(c, "nothing to separate in \"%s\": %s. mesh_select {object, faces: [...]} picks some of its faces: "
                                   "nothing was changed",
                                o->name, all ? "every face is selected" : "no face is selected");
            if (mode == SEPARATE_MATERIAL)
                return mcp_fail(c, "nothing to separate in \"%s\": its faces use one material slot (set_mesh_data materials gives faces other slots): "
                                   "nothing was changed",
                                o->name);
            return mcp_fail(c, "nothing to separate in \"%s\": it is one connected piece (mode selected cuts the faces you pick): nothing was changed",
                            o->name);
        }
        total += parts - 1;
        if (total > SEPARATE_PARTS_MAX)
            return mcp_fail(c, "this would make %u new objects, the limit is %d per call: separate by selected faces in groups (mesh_select), or by "
                               "material: nothing was changed",
                            total, SEPARATE_PARTS_MAX);
    }
    int made[OP_OBJECTS_MAX + 1], n = 0, sources[OP_OBJECTS_MAX], nsrc = 0;
    Warnings warn = { 0 };
    for (int k = 0; k < list->n; k++) {
        int i = list->index[k], mods[1];
        bool has_mods = mods_of_object(s, i, mods, 1) > 0;
        int got = object_separate(s, i, mode, made + n, OP_OBJECTS_MAX - n);
        if (got <= 0) {
            if (!n) return mcp_fail(c, "out of memory: nothing was changed");
            warn_add(&warn, "\"%s\" was not separated (out of memory)", s->objects[i].name);
            continue;
        }
        n += got;
        sources[nsrc++] = i;
        if (has_mods) warn_add(&warn, "the new objects don't have the modifiers of \"%s\" (add_modifier)", s->objects[i].name);
    }
    scene_deselect_all(s);
    for (int k = 0; k < nsrc; k++) s->objects[sources[k]].selected = true;
    for (int k = 0; k < n; k++) s->objects[made[k]].selected = true;
    s->active = sources[0];
    done(c);
    JsonWriter w;
    answer_begin(&w, OOP_SEPARATE, s, made, n); // the new ones; "from": what is left of the sources
    jw_names(&w, "from", s, sources, nsrc);
    answer_end(c, &w, OOP_SEPARATE, &warn);
    return MCP_DONE;
}

// --- origin and apply_transform ---------------------------------------------------------------------------------------

// Mesh and curve objects the operators of object_ops.h change (they skip, in silence, what is refused here).
static bool data_editable(McpCall* c, Scene* s, const ObjList* list) {
    scene_update_world(s);
    for (int k = 0; k < list->n; k++) {
        int i = list->index[k];
        const Object* o = &s->objects[i];
        int users = 0;
        if (o->type == OBJ_MESH && o->mesh >= 0) users = s->meshes[o->mesh].refcount;
        else if (o->type == OBJ_CURVE && o->curve >= 0 && o->curve < s->curve_cap) users = s->curves[o->curve].refcount;
        else return mcp_fail(c, "\"%s\" is not a mesh or curve object: this op changes their data: nothing was changed", o->name), false;
        if (users > 1)
            return mcp_fail(c, "the data of \"%s\" is shared with other objects (linked duplicates). Make an own copy (object_op duplicate without "
                               "linked, delete_objects the original): nothing was changed",
                            o->name),
                   false;
        if (!o->visible)
            return mcp_fail(c, "\"%s\" is hidden: show it first (set_data objects[\"name\"].hide false, or its collection): nothing was changed", o->name),
                   false;
        if (o->type == OBJ_MESH && !no_multires(c, s, i)) return false;
        mat4 inv;
        if (o->scale.x == 0.0f || o->scale.y == 0.0f || o->scale.z == 0.0f || !mat4_inverse(object_matrix(o), &inv))
            return mcp_fail(c, "\"%s\" has a scale of zero on an axis: set its scale first (transform_objects): nothing was changed", o->name), false;
    }
    return true;
}

static void answer_placed(McpCall* c, int op, const ObjList* list) {
    Scene* s = c->host->scene;
    JsonWriter w;
    answer_begin(&w, op, s, list->index, list->n);
    jw_key(&w, "placed");
    jw_arr_begin(&w);
    for (int k = 0; k < list->n; k++) mcp_write_object_brief(&w, s, list->index[k]);
    jw_arr_end(&w);
    answer_end(c, &w, op, NULL);
}

static int op_origin(McpCall* c, const ObjList* list) {
    Scene* s = c->host->scene;
    static const struct {
        const char* name;
        int mode, center;
    } kinds[] = { { "geometry", OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_MEDIAN },
                  { "bounds", OBJ_ORIGIN_TO_GEOMETRY, OBJ_CENTER_BOUNDS },
                  { "mass_surface", OBJ_ORIGIN_TO_MASS_SURFACE, OBJ_CENTER_MEDIAN },
                  { "mass_volume", OBJ_ORIGIN_TO_MASS_VOLUME, OBJ_CENTER_MEDIAN },
                  { "to_point", OBJ_ORIGIN_TO_CURSOR, OBJ_CENTER_MEDIAN },
                  { "geometry_to_origin", OBJ_ORIGIN_GEOMETRY_TO_ORIGIN, OBJ_CENTER_MEDIAN } };
    const char* os = mcp_arg_str(c, "origin", "");
    int kind = -1;
    for (int k = 0; k < (int)(sizeof kinds / sizeof kinds[0]); k++)
        if (strcmp(os, kinds[k].name) == 0) kind = k;
    if (kind < 0)
        return mcp_fail(c, "origin needs \"origin\": geometry (median of the vertices), bounds, mass_surface, mass_volume, to_point (with \"point\") or "
                           "geometry_to_origin (the mesh moves to the origin): nothing was changed");
    bool to_point = kinds[kind].mode == OBJ_ORIGIN_TO_CURSOR;
    vec3 point = v3(0, 0, 0);
    const JsonValue* pv = mcp_arg(c, "point");
    if (to_point) {
        if (!pv || pv->type != JSON_ARRAY || !mcp_arg_vec3(c, "point", &point) || !isfinite(point.x) || !isfinite(point.y) || !isfinite(point.z))
            return mcp_fail(c, "origin to_point needs \"point\": a world position [x,y,z]: nothing was changed");
    } else if (given(c, "point")) return mcp_fail(c, "\"point\" goes with origin to_point: nothing was changed");
    if (!data_editable(c, s, list)) return MCP_DONE;
    select_these(s, list->index, list->n);
    vec3 cursor = s->cursor;
    if (to_point) s->cursor = point; // the operator's "to the 3D cursor"; the cursor goes back
    int skipped = 0, changed = 0;
    // one at a time, parents' matrices up to date for the next one
    for (int k = 0; k < list->n; k++) {
        for (int j = 0; j < list->n; j++) s->objects[list->index[j]].selected = j == k;
        scene_update_world(s);
        changed += object_set_origin(s, kinds[kind].mode, kinds[kind].center, &skipped);
    }
    s->cursor = cursor;
    select_these(s, list->index, list->n);
    if (!changed) return mcp_fail(c, "no origin could be moved: nothing was changed");
    done(c);
    answer_placed(c, OOP_ORIGIN, list);
    return MCP_DONE;
}

static int op_apply(McpCall* c, const ObjList* list) {
    Scene* s = c->host->scene;
    static const char* const names[] = { "location", "rotation", "scale", "rotation_scale", "all" };
    static const int bits[] = { OBJ_APPLY_LOC, OBJ_APPLY_ROT, OBJ_APPLY_SCALE, OBJ_APPLY_ROT_SCALE, OBJ_APPLY_ALL };
    int parts = OBJ_APPLY_ALL;
    if (given(c, "parts")) {
        const char* wanted[8];
        const JsonValue* v = mcp_arg(c, "parts");
        int n = mcp_arg_names(c, "parts", wanted, 8);
        bool ok = n > 0 && !(v->type == JSON_ARRAY && (size_t)n != json_len(v));
        parts = 0;
        for (int k = 0; ok && k < n; k++) {
            int bit = 0;
            for (int j = 0; j < 5; j++)
                if (strcmp(wanted[k], names[j]) == 0) bit = bits[j];
            ok = bit != 0;
            parts |= bit;
        }
        if (!ok) return mcp_fail(c, "\"parts\" takes location, rotation, scale, rotation_scale or all (default all): nothing was changed");
    }
    if (!data_editable(c, s, list)) return MCP_DONE;
    select_these(s, list->index, list->n);
    int skipped = 0, changed = 0;
    for (int k = 0; k < list->n; k++) { // one at a time, as origin: a parent's change reaches its child's matrix first
        for (int j = 0; j < list->n; j++) s->objects[list->index[j]].selected = j == k;
        scene_update_world(s);
        changed += object_apply_transform(s, parts, &skipped);
    }
    select_these(s, list->index, list->n);
    if (!changed) return mcp_fail(c, "no transform could be applied: nothing was changed");
    done(c);
    answer_placed(c, OOP_APPLY, list);
    return MCP_DONE;
}

// --- The tool ---------------------------------------------------------------------------------------------------------

static int t_object_op(McpCall* c) {
    const char* ops = mcp_arg_str(c, "op", "");
    int op = -1;
    for (int k = 0; k < OOP_COUNT; k++)
        if (strcmp(ops, k_ops[k]) == 0) op = k;
    if (op < 0) return mcp_fail(c, "\"op\" is required: duplicate, join, separate, origin or apply_transform: nothing was changed");
    for (int k = 0; k < (int)(sizeof k_op_args / sizeof k_op_args[0]); k++)
        if (k_op_args[k].op != op && given(c, k_op_args[k].key))
            return mcp_fail(c, "\"%s\" goes with op=%s, not %s: nothing was changed", k_op_args[k].key, k_ops[k_op_args[k].op], k_ops[op]);
    ObjList list;
    if (!arg_objects(c, &list)) return MCP_DONE;
    switch (op) {
    case OOP_DUPLICATE: return op_duplicate(c, &list);
    case OOP_JOIN: return op_join(c, &list);
    case OOP_SEPARATE: return op_separate(c, &list);
    case OOP_ORIGIN: return op_origin(c, &list);
    default: return op_apply(c, &list);
    }
}

static const McpToolInfo k_object_tools[] = {
    { "object_op", "Object operations",
      "Acts on whole objects by name (no selection needed; one undo step) and answers the names. op=duplicate: copies in the order asked "
      "(\"objects\" = the new names; linked shares the mesh). join: the others go into \"into\" (default the first), their modifiers "
      "dropped. separate: mode selected (faces picked by mesh_select) | material | loose; \"objects\" = the new ones. origin: geometry | "
      "bounds | mass_surface | mass_volume | to_point (with point) | geometry_to_origin. apply_transform: parts (default all) into the data.",
      "{\"type\":\"object\",\"properties\":{\"op\":{\"type\":\"string\",\"enum\":[\"duplicate\",\"join\",\"separate\",\"origin\",\"apply_transform\"]},"
      "\"objects\":{\"type\":[\"array\",\"string\"],\"items\":{\"type\":\"string\"},\"description\":\"names, at most 256\"},"
      "\"linked\":{\"type\":\"boolean\",\"description\":\"duplicate\"},\"into\":{\"type\":\"string\",\"description\":\"join: the one that stays\"},"
      "\"mode\":{\"type\":\"string\",\"enum\":[\"selected\",\"material\",\"loose\"],\"description\":\"separate, at most 256 new objects\"},"
      "\"origin\":{\"type\":\"string\",\"enum\":[\"geometry\",\"bounds\",\"mass_surface\",\"mass_volume\",\"to_point\",\"geometry_to_origin\"]},"
      "\"point\":{\"type\":\"array\",\"items\":{\"type\":\"number\"},\"description\":\"origin to_point: world [x,y,z]\"},"
      "\"parts\":{\"type\":[\"array\",\"string\"],\"items\":{\"type\":\"string\"},\"description\":\"apply_transform: location rotation scale "
      "rotation_scale all\"}},\"required\":[\"op\",\"objects\"]}",
      true, false, true, t_object_op },
};

McpToolTable mcp_tools_object_table(void) {
    return (McpToolTable){ k_object_tools, (int)(sizeof k_object_tools / sizeof k_object_tools[0]) };
}

// The operators on the scene's data (op_registry.h): they take arguments and run at once, with or without the
// program's window. Each one is a thin call to what the program already does (scene.h, object_ops.h, anim.h,
// data_api.h).
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "anim.h"
#include "collection.h"
#include "data_api.h"
#include "fileio.h"
#include "image.h"
#include "i18n.h"
#include "object_ops.h"
#include "op_registry.h"
#include "lattice_object.h"
#include "mode_ops.h"
#include "skin_layers.h"
#include "platform.h"
#include "render.h"
#include "scene.h"
#include "script.h"
#include "view3d.h"

static bool has_scene(const OpContext* c, const OpDef* def) {
    (void)def;
    return c->scene != NULL && (!c->data_ok || c->data_ok(c->app));
}

static bool has_selection(const OpContext* c, const OpDef* def) {
    return has_scene(c, def) && scene_selected_count(c->scene) > 0;
}

// Reading never changes anything: allowed in any mode.
static bool can_read(const OpContext* c, const OpDef* def) {
    (void)def;
    return c->scene != NULL;
}

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; name && i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static int op_select_all(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    const char* action = op_arg_text(a, "action", "select");
    if (strcmp(action, "select") == 0) scene_select_all(s);
    else if (strcmp(action, "deselect") == 0) scene_deselect_all(s);
    else if (strcmp(action, "invert") == 0) {
        for (int i = 0; i < s->object_count; i++)
            if (s->objects[i].visible && !s->objects[i].coll_hide_select) s->objects[i].selected = !s->objects[i].selected;
    } else {
        snprintf(c->message, sizeof c->message, TR("action: select, deselect ou invert (\"%s\")"), action);
        return OP_REFUSED;
    }
    snprintf(c->message, sizeof c->message, "%d", scene_selected_count(s));
    return OP_DONE;
}

static int op_select(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int i = find_object(s, op_arg_text(a, "name", ""));
    if (i < 0) {
        snprintf(c->message, sizeof c->message, TR("não há objeto chamado \"%s\""), op_arg_text(a, "name", ""));
        return OP_REFUSED;
    }
    if (!op_arg_bool(a, "extend", false)) scene_deselect_all(s);
    s->objects[i].selected = true;
    s->active = i;
    return OP_DONE;
}

static int op_add(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    static const char* const prims[] = { "plane", "cube", "sphere", "icosphere", "cylinder", "cone", "torus" };
    static const PrimitiveType prim_types[] = { PRIM_PLANE, PRIM_CUBE, PRIM_UV_SPHERE, PRIM_ICO_SPHERE, PRIM_CYLINDER, PRIM_CONE, PRIM_TORUS };
    const char* type = op_arg_text(a, "type", "cube");
    vec3 at = v3((float)op_arg_num(a, "x", 0), (float)op_arg_num(a, "y", 0), (float)op_arg_num(a, "z", 0));
    int made = -1;
    for (int i = 0; i < 7; i++)
        if (strcmp(type, prims[i]) == 0) made = scene_add_primitive(s, prim_types[i], at);
    if (made < 0 && strcmp(type, "empty") == 0) made = scene_add_empty(s, at);
    else if (made < 0 && strcmp(type, "camera") == 0) made = scene_add_camera(s, at, v3(0, 0, 0));
    else if (made < 0 && strcmp(type, "light") == 0) made = scene_add_light(s, at);
    else if (made < 0 && strcmp(type, "armature") == 0) made = scene_add_armature(s, at);
    else if (made < 0 && strcmp(type, "lattice") == 0) made = lattice_object_add(s, at);
    if (made < 0) {
        snprintf(c->message, sizeof c->message, TR("type: plane, cube, sphere, icosphere, cylinder, cone, torus, empty, camera, light, armature ou lattice (\"%s\")"), type);
        return OP_REFUSED;
    }
    scene_deselect_all(s);
    s->objects[made].selected = true;
    s->active = made;
    const char* name = op_arg_text(a, "name", "");
    if (name[0]) scene_rename_object(s, made, name);
    snprintf(c->message, sizeof c->message, "%s", s->objects[made].name);
    return OP_DONE;
}

static int op_delete(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def, (void)a;
    int freed[64];
    int before = c->scene->object_count;
    if (c->delete_selected) c->delete_selected(c->app); // the program's own delete (and its undo step)
    else scene_delete_selected(c->scene, freed, 64);
    snprintf(c->message, sizeof c->message, "%d", before - c->scene->object_count);
    if (c->delete_selected) return OP_NOTHING; // its step is already pushed
    return c->scene->object_count != before ? OP_DONE : OP_NOTHING;
}

static int op_duplicate(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    int n = scene_duplicate_selected_ex(c->scene, op_arg_bool(a, "linked", false));
    snprintf(c->message, sizeof c->message, "%d", n);
    return n > 0 ? OP_DONE : OP_NOTHING;
}

// translate / rotate (degrees) / scale: the same amount on every selected object
static int op_transform(OpContext* c, const OpDef* def, const OpArgs* a) {
    Scene* s = c->scene;
    float x = (float)op_arg_num(a, "x", 0), y = (float)op_arg_num(a, "y", 0), z = (float)op_arg_num(a, "z", 0);
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected) continue;
        if (strcmp(def->id, "object.translate") == 0) o->loc = v3_add(o->loc, v3(x, y, z));
        else if (strcmp(def->id, "object.rotate") == 0) o->rot = v3_add(o->rot, v3(TL_DEG2RAD(x), TL_DEG2RAD(y), TL_DEG2RAD(z)));
        else o->scale = v3(o->scale.x * x, o->scale.y * y, o->scale.z * z);
        n++;
    }
    snprintf(c->message, sizeof c->message, "%d", n);
    return n ? OP_DONE : OP_NOTHING;
}

static int op_apply(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    static const char* const names[] = { "location", "rotation", "scale", "rotation_scale", "all" };
    static const int parts[] = { OBJ_APPLY_LOC, OBJ_APPLY_ROT, OBJ_APPLY_SCALE, OBJ_APPLY_ROT_SCALE, OBJ_APPLY_ALL };
    const char* what = op_arg_text(a, "what", "all");
    for (int i = 0; i < 5; i++)
        if (strcmp(what, names[i]) == 0) {
            int skipped = 0, n = object_apply_transform(c->scene, parts[i], &skipped);
            snprintf(c->message, sizeof c->message, "%d", n);
            return n > 0 ? OP_DONE : OP_NOTHING;
        }
    snprintf(c->message, sizeof c->message, TR("what: location, rotation, scale, rotation_scale ou all (\"%s\")"), what);
    return OP_REFUSED;
}

static int op_group(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)a;
    int r = strcmp(def->id, "object.group") == 0 ? object_group(c->scene) : object_ungroup(c->scene);
    if (strcmp(def->id, "object.group") == 0) return r >= 0 ? OP_DONE : OP_NOTHING;
    return r > 0 ? OP_DONE : OP_NOTHING;
}

// Armature Deform on a child just parented, as the menu's Set Parent To: the Armature modifier, then the weights.
// False (why in c->message) when the weights could not be made.
static bool deform_child(OpContext* c, int child, int parent, WeightMethod method) {
    Scene* s = c->scene;
    Object* o = &s->objects[child];
    const Armature* arm = object_armature_c(s, &s->objects[parent]);
    mat4 inv;
    if (!arm || !mat4_inverse(object_matrix(o), &inv)) return true; // as the menu: nothing to weight
    o->deform_modifier = true;
    o->deform_armature = parent;
    mat4 rel = mat4_mul(inv, object_matrix(&s->objects[parent]));
    Mesh* m = &s->meshes[o->mesh];
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    WeightOutcome out = WEIGHT_OUTCOME_OK;
    if (method == WEIGHTS_AUTO) { // waits for the job (a script's next line counts on the weights)
        armature_create_weights(arm, rel, m, WEIGHTS_EMPTY);
        WeightJob* j = weight_job_start(arm, rel, m);
        int filled = weight_job_apply(j, m);
        out = j ? weight_job_outcome(j, filled, false) : WEIGHT_OUTCOME_FAILED;
        weight_job_free(j);
    } else armature_create_weights(arm, rel, m, method);
    skin_tool_end(m, &guard, false);
    const char* msg = weight_outcome_msg(out);
    if (msg) snprintf(c->message, sizeof c->message, TR(msg), o->name);
    return !msg;
}

static int op_parent_set(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int parent = find_object(s, op_arg_text(a, "parent", ""));
    if (parent < 0) {
        snprintf(c->message, sizeof c->message, TR("não há objeto chamado \"%s\""), op_arg_text(a, "parent", ""));
        return OP_REFUSED;
    }
    const char* bone = op_arg_text(a, "bone", "");
    const char* weights = op_arg_text(a, "weights", "");
    const Armature* arm = object_armature_c(s, &s->objects[parent]);
    if ((bone[0] || weights[0]) && !arm) {
        snprintf(c->message, sizeof c->message, "%s", TR("O objeto ativo precisa ser uma armature"));
        return OP_REFUSED;
    }
    if (bone[0] && weights[0]) {
        snprintf(c->message, sizeof c->message, "%s", TR("bone e weights não combinam: use um dos dois"));
        return OP_REFUSED;
    }
    if (bone[0] && armature_find_bone(arm, bone) < 0) {
        snprintf(c->message, sizeof c->message, TR("não há osso chamado \"%s\""), bone);
        return OP_REFUSED;
    }
    int method = -1;
    if (weights[0]) {
        method = strcmp(weights, "auto") == 0 ? WEIGHTS_AUTO : strcmp(weights, "envelope") == 0 ? WEIGHTS_ENVELOPE
                 : strcmp(weights, "empty") == 0 ? WEIGHTS_EMPTY : -1;
        if (method < 0) {
            snprintf(c->message, sizeof c->message, TR("weights: auto, envelope ou empty (\"%s\")"), weights);
            return OP_REFUSED;
        }
    }
    bool cycle = false, failed = false;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected || i == parent) continue;
        if (!scene_set_parent(s, i, parent, bone[0] ? PARENT_BONE : PARENT_OBJECT, bone[0] ? bone : NULL, PARENT_SET_OBJECT)) {
            cycle = true;
            continue;
        }
        n++;
        if (method >= 0 && s->objects[i].type == OBJ_MESH && s->objects[i].mesh >= 0)
            failed |= !deform_child(c, i, parent, (WeightMethod)method);
    }
    if (n && (bone[0] || method >= 0)) scene_evaluate(s, -1);
    if (n && !failed) snprintf(c->message, sizeof c->message, "%d", n);
    if (cycle && !n) {
        snprintf(c->message, sizeof c->message, "%s", TR("Não é possível: criaria um ciclo de parentesco"));
        return OP_REFUSED;
    }
    return n ? OP_DONE : OP_NOTHING;
}

// --- Rig by script: bones, vertex groups and the pose, without Edit or Pose Mode -------------------------------------

// The armature object an argument names ("": the active one). -1 with why in c->message.
static int arg_armature(OpContext* c, const OpArgs* a) {
    Scene* s = c->scene;
    const char* name = op_arg_text(a, "armature", "");
    int i = name[0] ? find_object(s, name) : s->active;
    if (i >= 0 && i < s->object_count && s->objects[i].type == OBJ_ARMATURE && object_armature(s, &s->objects[i])) return i;
    snprintf(c->message, sizeof c->message, "%s", TR("armature: dê o nome do objeto armature (ou deixe-o ativo)"));
    return -1;
}

// "(x, y, z)" or "x y z"; "" keeps v. False with why in c->message.
static bool arg_vec(OpContext* c, const OpArgs* a, const char* name, vec3* v) {
    const char* t = op_arg_text(a, name, "");
    if (!t[0]) return true;
    DataValue d = data_parse(t);
    if (d.type != 'v' || d.n != 3) {
        snprintf(c->message, sizeof c->message, TR("\"%s\" espera três números"), name);
        return false;
    }
    *v = v3((float)d.num[0], (float)d.num[1], (float)d.num[2]);
    return true;
}

static int arg_bone(OpContext* c, const Armature* arm, const char* name) {
    int b = armature_find_bone(arm, name);
    if (b < 0) snprintf(c->message, sizeof c->message, TR("não há osso chamado \"%s\""), name);
    return b;
}

static int op_bone_add(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int obj = arg_armature(c, a);
    if (obj < 0) return OP_REFUSED;
    Armature* arm = object_armature(s, &s->objects[obj]);
    const char* name = op_arg_text(a, "name", "");
    vec3 head = v3(0, 0, 0), tail = v3(0, 0, 0);
    if (!arg_vec(c, a, "head", &head) || !arg_vec(c, a, "tail", &tail)) return OP_REFUSED;
    int parent = -1;
    const char* pn = op_arg_text(a, "parent", "");
    if (pn[0] && (parent = arg_bone(c, arm, pn)) < 0) return OP_REFUSED;
    bool connected = parent >= 0 && op_arg_bool(a, "connected", false);
    if (connected) head = arm->bones[parent].tail;
    vec3 d = v3(tail.x - head.x, tail.y - head.y, tail.z - head.z);
    if (!name[0] || d.x * d.x + d.y * d.y + d.z * d.z < 1e-10f) {
        snprintf(c->message, sizeof c->message, "%s", TR("o osso precisa de nome e de comprimento (head diferente de tail)"));
        return OP_REFUSED;
    }
    int b = armature_add_bone(arm, name, head, tail);
    if (b < 0) return OP_REFUSED;
    if (parent >= 0) armature_set_bone_parent(arm, b, parent, connected);
    arm->bones[b].roll = TL_DEG2RAD((float)op_arg_num(a, "roll", 0));
    arm->bones[b].deform = op_arg_bool(a, "deform", true);
    arm->active = b;
    armature_update(arm);
    scene_evaluate(s, -1);
    snprintf(c->message, sizeof c->message, "%s", arm->bones[b].name); // a taken name gets a suffix
    return OP_DONE;
}

static int op_bone_delete(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int obj = arg_armature(c, a);
    if (obj < 0) return OP_REFUSED;
    Armature* arm = object_armature(s, &s->objects[obj]);
    int b = arg_bone(c, arm, op_arg_text(a, "name", ""));
    if (b < 0) return OP_REFUSED;
    armature_select_all(arm, 1, true);
    arm->bones[b].select = true;
    int n = armature_delete_selected(arm);
    armature_update(arm);
    scene_evaluate(s, -1);
    return n ? OP_DONE : OP_NOTHING;
}

// "all" or indices and ranges ("0-7,12"); checked whole before any weight changes.
static bool verts_walk(const char* list, uint32_t count, uint8_t* mark) {
    if (strcmp(list, "all") == 0) {
        memset(mark, 1, count);
        return true;
    }
    const char* p = list;
    bool any = false;
    while (*p) {
        while (*p == ' ' || *p == ',') p++;
        if (!*p) break;
        if (*p < '0' || *p > '9') return false;
        char* end;
        unsigned long from = strtoul(p, &end, 10), to = from;
        p = end;
        if (*p == '-') {
            if (p[1] < '0' || p[1] > '9') return false;
            to = strtoul(p + 1, &end, 10);
            p = end;
        }
        if (from > to || to >= count || (*p && *p != ' ' && *p != ',')) return false;
        for (unsigned long v = from; v <= to; v++) mark[v] = 1;
        any = true;
    }
    return any;
}

static int op_vgroup_assign(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    const char* on = op_arg_text(a, "object", "");
    int obj = on[0] ? find_object(s, on) : s->active;
    if (obj < 0 || obj >= s->object_count || s->objects[obj].type != OBJ_MESH || s->objects[obj].mesh < 0) {
        snprintf(c->message, sizeof c->message, "%s", TR("object: dê o nome de um objeto de malha (ou deixe-o ativo)"));
        return OP_REFUSED;
    }
    Mesh* m = &s->meshes[s->objects[obj].mesh];
    const char* group = op_arg_text(a, "group", "");
    const char* list = op_arg_text(a, "verts", "all");
    uint8_t* mark = calloc(m->vert_count ? m->vert_count : 1, 1);
    if (!mark || !group[0] || !verts_walk(list, m->vert_count, mark)) {
        snprintf(c->message, sizeof c->message, TR("verts: all ou índices e intervalos (0-7,12) abaixo de %u; group: o nome"), m->vert_count);
        free(mark);
        return OP_REFUSED;
    }
    int g = mesh_vgroup_find(m, group);
    if (g < 0) g = mesh_vgroup_add(m, group);
    if (g < 0) {
        free(mark);
        return OP_REFUSED;
    }
    m->vgroup_active = g; // what the paint.weight_* operators work on
    float w = (float)op_arg_num(a, "weight", 1);
    bool replace = op_arg_bool(a, "replace", false);
    uint32_t n = 0;
    SkinLockGuard guard;
    skin_tool_begin(m, &guard);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (mark[v]) {
            mesh_set_weight(m, g, v, w);
            n++;
        } else if (replace) mesh_set_weight(m, g, v, 0.0f);
    }
    mesh_weights_changed(m);
    skin_tool_end(m, &guard, false);
    free(mark);
    scene_evaluate(s, -1);
    snprintf(c->message, sizeof c->message, "%u", n);
    return OP_DONE;
}

static int op_pose_bone_set(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int obj = arg_armature(c, a);
    if (obj < 0) return OP_REFUSED;
    Armature* arm = object_armature(s, &s->objects[obj]);
    int b = arg_bone(c, arm, op_arg_text(a, "bone", ""));
    if (b < 0) return OP_REFUSED;
    int group = (op_arg_text(a, "location", "")[0] ? KEY_LOC : 0) | (op_arg_text(a, "rotation", "")[0] ? KEY_ROT : 0) |
                (op_arg_text(a, "scale", "")[0] ? KEY_SCALE : 0);
    bool key = op_arg_bool(a, "key", false);
    vec3 loc, rot = v3(0, 0, 0), scale;
    vec3 check = v3(0, 0, 0);
    if (!arg_vec(c, a, "location", &check) || !arg_vec(c, a, "rotation", &check) || !arg_vec(c, a, "scale", &check)) return OP_REFUSED;
    float frame = (float)op_arg_num(a, "frame", (double)s->frame_current);
    if (key && (int)frame != s->frame_current) { // there first, so the layers solve from the right pose
        s->frame_current = (int)frame;
        anim_evaluate_scene(s, frame);
        scene_evaluate(s, -1);
    }
    Bone* bone = &arm->bones[b];
    loc = bone->loc;
    scale = bone->scale;
    arg_vec(c, a, "location", &loc);
    arg_vec(c, a, "rotation", &rot);
    arg_vec(c, a, "scale", &scale);
    bone->loc = loc;
    bone->scale = scale;
    if (group & KEY_ROT) quat_from_mat4(mat4_euler_xyz(v3(TL_DEG2RAD(rot.x), TL_DEG2RAD(rot.y), TL_DEG2RAD(rot.z))), bone->quat);
    if (key) {
        int n = anim_key_bone(s, obj, b, frame, group ? group : KEY_ALL, s->layer_active, 0);
        if (n < 0) {
            snprintf(c->message, sizeof c->message, "%s", TR("a camada de animação está travada ou com peso 0"));
            return OP_REFUSED;
        }
        anim_evaluate_scene(s, frame);
        snprintf(c->message, sizeof c->message, "%d", n);
    }
    armature_update(arm);
    scene_evaluate(s, -1);
    return group || key ? OP_DONE : OP_NOTHING;
}

static int op_shade_smooth(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    bool smooth = op_arg_bool(a, "smooth", true);
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected || s->objects[i].type != OBJ_MESH || s->objects[i].mesh < 0) continue;
        mesh_set_smooth(&s->meshes[s->objects[i].mesh], smooth);
        n++;
    }
    if (n) scene_evaluate(s, -1);
    snprintf(c->message, sizeof c->message, "%d", n);
    return n ? OP_DONE : OP_NOTHING;
}

static void count_curve(Scene* s, const AnimCurveRef* r, void* user) {
    (void)s, (void)r;
    ++*(int*)user;
}

static int op_extrapolation(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    static const char* const names[] = { "constant", "linear", "cycle", "cycle_offset", "pingpong" }; // Extrapolation
    const char* mode = op_arg_text(a, "mode", "cycle");
    for (int i = 0; i < EXTRAP_COUNT; i++) {
        if (strcmp(mode, names[i]) != 0) continue;
        AnimFilter f;
        memset(&f, 0, sizeof f);
        f.selected_only = true;
        f.all_bones = true;
        f.layer = -1;
        f.object = -1;
        int n = 0;
        anim_each_curve(c->scene, &f, count_curve, &n);
        anim_curves_set_extrapolation(c->scene, &f, i, i, false);
        snprintf(c->message, sizeof c->message, "%d", n);
        return n ? OP_DONE : OP_NOTHING;
    }
    snprintf(c->message, sizeof c->message, TR("mode: constant, linear, cycle, cycle_offset ou pingpong (\"%s\")"), mode);
    return OP_REFUSED;
}

static int op_parent_clear(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int n = 0;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected && s->objects[i].parent >= 0) {
            scene_clear_parent(s, i, op_arg_bool(a, "keep_transform", true));
            n++;
        }
    return n ? OP_DONE : OP_NOTHING;
}

static int op_keyframe(OpContext* c, const OpDef* def, const OpArgs* a) {
    Scene* s = c->scene;
    static const char* const names[] = { "location", "rotation", "scale", "all" };
    static const int groups[] = { KEY_LOC, KEY_ROT, KEY_SCALE, KEY_ALL };
    const char* channels = op_arg_text(a, "channels", "all");
    int group = 0;
    for (int i = 0; i < 4; i++)
        if (strcmp(channels, names[i]) == 0) group = groups[i];
    if (!group) {
        snprintf(c->message, sizeof c->message, TR("channels: location, rotation, scale ou all (\"%s\")"), channels);
        return OP_REFUSED;
    }
    float frame = (float)op_arg_num(a, "frame", (double)s->frame_current);
    bool insert = strcmp(def->id, "anim.keyframe_insert") == 0;
    int n = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (!s->objects[i].selected) continue;
        int k = insert ? anim_key_object(s, i, frame, group, s->layer_active, 0) : anim_unkey_object(s, i, frame, s->layer_active);
        if (k > 0) n += k;
    }
    snprintf(c->message, sizeof c->message, "%d", n);
    return n ? OP_DONE : OP_NOTHING;
}

static int op_frame_set(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    int frame = (int)lround(op_arg_num(a, "frame", (double)s->frame_current));
    if (frame < s->frame_start) frame = s->frame_start;
    if (frame > s->frame_end) frame = s->frame_end;
    bool changed = frame != s->frame_current;
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame); // the animation at the frame, then what depends on it
    scene_evaluate(s, -1);
    if (changed) script_event(c, "frame_change", NULL);
    return changed ? OP_NOTHING : OP_NOTHING; // moving in time is not an undo step
}

static int op_data_get(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    DataValue v;
    char err[200];
    if (!data_get(c->scene, op_arg_text(a, "path", ""), &v, err, sizeof err)) {
        snprintf(c->message, sizeof c->message, "%s", err);
        return OP_REFUSED;
    }
    data_format(&v, c->message, sizeof c->message);
    return OP_NOTHING;
}

static int op_data_set(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    DataValue v = data_parse(op_arg_text(a, "value", ""));
    char err[200];
    if (!data_set(c->scene, op_arg_text(a, "path", ""), &v, err, sizeof err)) {
        snprintf(c->message, sizeof c->message, "%s", err);
        return OP_REFUSED;
    }
    return OP_DONE;
}

static const OpArgDef ARGS_SELECT_ALL[] = { { "action", 's', "select" } };
static const OpArgDef ARGS_SELECT[] = { { "name", 's', NULL }, { "extend", 'b', "false" } };
static const OpArgDef ARGS_ADD[] = { { "type", 's', "cube" }, { "x", 'n', "0" }, { "y", 'n', "0" }, { "z", 'n', "0" },
                                       { "name", 's', "" } };
static const OpArgDef ARGS_DUPLICATE[] = { { "linked", 'b', "false" } };
static const OpArgDef ARGS_XYZ0[] = { { "x", 'n', "0" }, { "y", 'n', "0" }, { "z", 'n', "0" } };
static const OpArgDef ARGS_XYZ1[] = { { "x", 'n', "1" }, { "y", 'n', "1" }, { "z", 'n', "1" } };
static const OpArgDef ARGS_APPLY[] = { { "what", 's', "all" } };
static const OpArgDef ARGS_PARENT[] = { { "parent", 's', NULL }, { "bone", 's', "" }, { "weights", 's', "" } };
static const OpArgDef ARGS_BONE_ADD[] = { { "name", 's', NULL }, { "tail", 's', NULL }, { "head", 's', "" }, { "parent", 's', "" },
                                            { "connected", 'b', "false" }, { "roll", 'n', "0" }, { "deform", 'b', "true" },
                                            { "armature", 's', "" } };
static const OpArgDef ARGS_BONE_DELETE[] = { { "name", 's', NULL }, { "armature", 's', "" } };
static const OpArgDef ARGS_VGROUP[] = { { "group", 's', NULL }, { "weight", 'n', "1" }, { "verts", 's', "all" }, { "object", 's', "" },
                                          { "replace", 'b', "false" } };
static const OpArgDef ARGS_POSE_BONE[] = { { "bone", 's', NULL }, { "location", 's', "" }, { "rotation", 's', "" }, { "scale", 's', "" },
                                             { "key", 'b', "false" }, { "frame", 'n', "" }, { "armature", 's', "" } };
static const OpArgDef ARGS_SHADE[] = { { "smooth", 'b', "true" } };
static const OpArgDef ARGS_EXTRAP[] = { { "mode", 's', "cycle" } };
static const OpArgDef ARGS_PARENT_CLEAR[] = { { "keep_transform", 'b', "true" } };
static const OpArgDef ARGS_KEY[] = { { "channels", 's', "all" }, { "frame", 'n', "" } };
static const OpArgDef ARGS_FRAME[] = { { "frame", 'n', NULL } };
static const OpArgDef ARGS_DATA_GET[] = { { "path", 's', NULL } };
static const OpArgDef ARGS_DATA_SET[] = { { "path", 's', NULL }, { "value", 's', NULL } };

// --- Files and render (for scripts and the command line) ------------------------------------------------------------

static int op_file_save(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    View3D dv;
    const View3D* v = c->view;
    if (!v) {
        view3d_init(&dv);
        v = &dv;
    }
    const char* path = op_arg_text(a, "path", "");
    char err[200] = "";
    if (!scene_save_file(c->scene, v, path, err, sizeof err)) {
        snprintf(c->message, sizeof c->message, TR("Erro ao salvar: %s"), err);
        return OP_REFUSED;
    }
    snprintf(c->message, sizeof c->message, TR("Salvo: %s"), path);
    script_event(c, "save_post", NULL);
    return OP_NOTHING; // a copy on disk: the scene did not change
}

static int op_file_open(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    const char* path = op_arg_text(a, "path", "");
    if (c->open_path) { // the program opens it its own way (between frames, asking about unsaved changes)
        if (!c->open_path(c->app, path)) {
            snprintf(c->message, sizeof c->message, TR("Erro ao abrir: %s"), path);
            return OP_REFUSED;
        }
        return OP_NOTHING;
    }
    Scene* loaded = calloc(1, sizeof *loaded);
    char err[200] = "";
    if (!loaded || !scene_load_file(loaded, NULL, path, err, sizeof err)) {
        snprintf(c->message, sizeof c->message, TR("Erro ao abrir: %s"), loaded ? err : "");
        free(loaded);
        return OP_REFUSED;
    }
    scene_clear(c->scene);
    *c->scene = *loaded; // takes what was loaded
    free(loaded);
    scene_evaluate(c->scene, -1);
    script_event(c, "load_post", NULL);
    return OP_NOTHING;
}

// The scene's camera rendered on the CPU to a PNG, waiting until it is done (the image the F12 render of the Cycles
// engine gives, through the scene's view transform).
static int op_render_image(OpContext* c, const OpDef* def, const OpArgs* a) {
    (void)def;
    Scene* s = c->scene;
    const char* path = op_arg_text(a, "path", "");
    int samples = (int)lround(op_arg_num(a, "samples", 0)), percent = (int)lround(op_arg_num(a, "percent", 0));
    int keep_samples = s->render.samples, keep_percent = s->render.res_percent;
    if (samples > 0) s->render.samples = samples;
    if (percent > 0) s->render.res_percent = percent;
    char err[200] = "";
    RenderJob* job = render_start(s, 0, err, sizeof err);
    s->render.samples = keep_samples;
    s->render.res_percent = keep_percent;
    if (!job) {
        snprintf(c->message, sizeof c->message, TR("O render não começou: %s"), err);
        return OP_REFUSED;
    }
    RenderStatus st;
    for (;;) {
        render_get_status(job, &st);
        if (st.finished) break;
        tl_sleep_seconds(0.004);
    }
    uint8_t* rgba = st.width > 0 && st.height > 0 && !st.cancelled ? malloc((size_t)st.width * st.height * 4) : NULL;
    bool ok = false;
    if (rgba) {
        ColorView cv = render_color_view(&s->render);
        render_resolve(job, &cv, rgba);
        ok = png_write_rgba(path, rgba, st.width, st.height);
        free(rgba);
    }
    render_free(job);
    if (!ok) {
        snprintf(c->message, sizeof c->message, TR("A imagem não pôde ser gravada: %s"), path);
        return OP_REFUSED;
    }
    snprintf(c->message, sizeof c->message, TR("Render %d x %d, %d amostras: %s"), st.width, st.height, st.samples_done, path);
    return OP_NOTHING;
}

// --- Weight Paint > Weights and Sculpt Curves > Select (mode_ops.h, plan item M7c): on the active object ---------
static bool can_weights(const OpContext* c, const OpDef* def) {
    (void)def;
    return c->scene != NULL && weights_active_mesh(c->scene, NULL) != NULL;
}

static bool can_curves(const OpContext* c, const OpDef* def) {
    (void)def;
    Hair* h = c->scene ? hair_active(c->scene) : NULL;
    return h != NULL && h->guides.count > 0;
}

static int op_weights(OpContext* c, const OpDef* def, const OpArgs* a) {
    int g = -1;
    Mesh* m = weights_active_mesh(c->scene, &g);
    if (!m) return OP_REFUSED;
    const char* what = def->id + strlen("paint.weight_");
    uint32_t n = 0;
    if (strcmp(what, "normalize") == 0) n = weights_normalize_group(m, g);
    else if (strcmp(what, "normalize_all") == 0 || strcmp(what, "limit_total") == 0) { // on the active skin layer, locked groups aside
        SkinLockGuard guard;
        skin_tool_begin(m, &guard);
        n = what[0] == 'n' ? mesh_weights_normalize(m, NULL, false) : mesh_weights_limit_total(m, (int)op_arg_num(a, "limit", 4), NULL, false);
        skin_tool_end(m, &guard, what[0] == 'n');
    }
    else if (strcmp(what, "invert") == 0) n = weights_invert(m, g);
    else if (strcmp(what, "clean") == 0) n = weights_clean(m, g, (float)op_arg_num(a, "limit", 0));
    else if (strcmp(what, "quantize") == 0) n = weights_quantize(m, g, (int)op_arg_num(a, "steps", 4));
    else if (strcmp(what, "levels") == 0) n = weights_levels(m, g, (float)op_arg_num(a, "offset", 0), (float)op_arg_num(a, "gain", 1));
    else if (strcmp(what, "smooth") == 0) n = weights_smooth(m, g, (float)op_arg_num(a, "factor", 0.5), (int)op_arg_num(a, "iterations", 1));
    else if (strcmp(what, "set") == 0) n = weights_fill(m, g, (float)op_arg_num(a, "weight", 1));
    else if (strcmp(what, "mirror") == 0) {
        int other = g;
        n = weights_mirror(m, g, op_arg_bool(a, "flip_names", true), (float)op_arg_num(a, "tolerance", 0.0001), &other, NULL);
        if (other != g) n++; // the other side's group was written
    }
    snprintf(c->message, sizeof c->message, "%u", n);
    return n ? OP_DONE : OP_NOTHING;
}

static int op_curves_select(OpContext* c, const OpDef* def, const OpArgs* a) {
    Hair* h = hair_active(c->scene);
    if (!h) return OP_REFUSED;
    uint32_t n;
    if (strcmp(def->id, "curves.select_random") == 0) {
        n = hair_select_random(h, (float)op_arg_num(a, "ratio", 0.5), (uint32_t)op_arg_num(a, "seed", 0));
    } else {
        const char* action = op_arg_text(a, "action", "select");
        int act = strcmp(action, "select") == 0 ? 0 : strcmp(action, "deselect") == 0 ? 1 : strcmp(action, "invert") == 0 ? 2 : -1;
        if (act < 0) {
            snprintf(c->message, sizeof c->message, TR("action: select, deselect ou invert (\"%s\")"), action);
            return OP_REFUSED;
        }
        n = hair_select_all(h, act);
    }
    if (n) hair_changed(h);
    snprintf(c->message, sizeof c->message, "%u", hair_selected_count(h));
    return n ? OP_DONE : OP_NOTHING;
}

static const OpArgDef ARGS_W_LIMIT[] = { { "limit", 'n', "4" } };
static const OpArgDef ARGS_W_CLEAN[] = { { "limit", 'n', "0" } };
static const OpArgDef ARGS_W_QUANT[] = { { "steps", 'n', "4" } };
static const OpArgDef ARGS_W_LEVELS[] = { { "offset", 'n', "0" }, { "gain", 'n', "1" } };
static const OpArgDef ARGS_W_SMOOTH[] = { { "factor", 'n', "0.5" }, { "iterations", 'n', "1" } };
static const OpArgDef ARGS_W_SET[] = { { "weight", 'n', "1" } };
static const OpArgDef ARGS_W_MIRROR[] = { { "flip_names", 'b', "true" }, { "tolerance", 'n', "0.0001" } };
static const OpArgDef ARGS_C_RANDOM[] = { { "ratio", 'n', "0.5" }, { "seed", 'n', "0" } };

static const OpArgDef ARGS_PATH[] = { { "path", 's', NULL } };
static const OpArgDef ARGS_RENDER[] = { { "path", 's', NULL }, { "samples", 'n', "0" }, { "percent", 'n', "0" } };

void op_scene_register(void) {
    static const OpDef ops[] = {
        { "object.select_all", N_("Selecionar tudo"), op_select_all, has_scene, ARGS_SELECT_ALL, 1, N_("Selecionar"), -1 },
        { "object.select", N_("Selecionar pelo nome"), op_select, has_scene, ARGS_SELECT, 2, N_("Selecionar"), -1 },
        { "object.add", N_("Adicionar objeto"), op_add, has_scene, ARGS_ADD, 5, N_("Adicionar objeto"), -1 },
        { "object.delete", N_("Excluir"), op_delete, has_selection, NULL, 0, N_("Excluir"), -1 },
        { "object.duplicate", N_("Duplicar"), op_duplicate, has_selection, ARGS_DUPLICATE, 1, N_("Duplicar"), -1 },
        { "object.translate", N_("Mover"), op_transform, has_selection, ARGS_XYZ0, 3, N_("Mover"), -1 },
        { "object.rotate", N_("Rotacionar"), op_transform, has_selection, ARGS_XYZ0, 3, N_("Rotacionar"), -1 },
        { "object.scale", N_("Escalar"), op_transform, has_selection, ARGS_XYZ1, 3, N_("Escalar"), -1 },
        { "object.apply", N_("Aplicar transformação"), op_apply, has_selection, ARGS_APPLY, 1, N_("Aplicar transformação"), -1 },
        { "object.group", N_("Agrupar objetos"), op_group, has_selection, NULL, 0, N_("Agrupar objetos"), -1 },
        { "object.ungroup", N_("Desagrupar objetos"), op_group, has_selection, NULL, 0, N_("Desagrupar objetos"), -1 },
        { "object.parent_set", N_("Definir pai"), op_parent_set, has_selection, ARGS_PARENT, 3, N_("Definir pai"), -1 },
        { "armature.bone_add", N_("Criar osso pelo nome"), op_bone_add, has_scene, ARGS_BONE_ADD, 8, N_("Criar osso pelo nome"), -1 },
        { "armature.bone_delete", N_("Excluir osso pelo nome"), op_bone_delete, has_scene, ARGS_BONE_DELETE, 2, N_("Excluir osso pelo nome"), -1 },
        { "object.vertex_group_assign", N_("Pesar vértices pelo índice"), op_vgroup_assign, has_scene, ARGS_VGROUP, 5, N_("Pesar vértices pelo índice"), -1 },
        { "pose.bone_set", N_("Posar osso pelo nome"), op_pose_bone_set, has_scene, ARGS_POSE_BONE, 7, N_("Posar osso pelo nome"), -1 },
        { "object.shade_smooth", N_("Sombreamento suave dos selecionados"), op_shade_smooth, has_selection, ARGS_SHADE, 1, N_("Sombreamento suave dos selecionados"), -1 },
        { "anim.extrapolation", N_("Extrapolação das curvas dos selecionados"), op_extrapolation, has_selection, ARGS_EXTRAP, 1, N_("Extrapolação das curvas dos selecionados"), -1 },
        { "object.parent_clear", N_("Limpar pai"), op_parent_clear, has_selection, ARGS_PARENT_CLEAR, 1, N_("Limpar pai"), -1 },
        { "anim.keyframe_insert", N_("Inserir keyframe"), op_keyframe, has_selection, ARGS_KEY, 2, N_("Inserir keyframe"), -1 },
        { "anim.keyframe_delete", N_("Excluir keyframe"), op_keyframe, has_selection, ARGS_KEY, 2, N_("Excluir keyframe"), -1 },
        { "scene.frame_set", N_("Ir para o quadro"), op_frame_set, has_scene, ARGS_FRAME, 1, NULL, -1 },
        { "data.get", N_("Ler propriedade"), op_data_get, can_read, ARGS_DATA_GET, 1, NULL, -1 },
        { "data.set", N_("Alterar propriedade"), op_data_set, has_scene, ARGS_DATA_SET, 2, N_("Alterar propriedade"), -1 },
        { "file.save", N_("Salvar cópia em"), op_file_save, can_read, ARGS_PATH, 1, NULL, -1 },
        { "file.open", N_("Abrir arquivo"), op_file_open, has_scene, ARGS_PATH, 1, NULL, -1 },
        { "render.image", N_("Renderizar imagem em arquivo"), op_render_image, can_read, ARGS_RENDER, 3, NULL, -1 },
        // plan item M7c: the Weights menu of Weight Paint and Select of Sculpt Curves
        { "paint.weight_normalize_all", N_("Normalizar tudo"), op_weights, can_weights, NULL, 0, N_("Normalizar tudo"), -1 },
        { "paint.weight_normalize", N_("Normalizar pesos"), op_weights, can_weights, NULL, 0, N_("Normalizar pesos"), -1 },
        { "paint.weight_mirror", N_("Espelhar pesos"), op_weights, can_weights, ARGS_W_MIRROR, 2, N_("Espelhar pesos"), -1 },
        { "paint.weight_invert", N_("Inverter pesos"), op_weights, can_weights, NULL, 0, N_("Inverter pesos"), -1 },
        { "paint.weight_clean", N_("Limpar pesos"), op_weights, can_weights, ARGS_W_CLEAN, 1, N_("Limpar pesos"), -1 },
        { "paint.weight_quantize", N_("Quantizar pesos"), op_weights, can_weights, ARGS_W_QUANT, 1, N_("Quantizar pesos"), -1 },
        { "paint.weight_levels", N_("Níveis dos pesos"), op_weights, can_weights, ARGS_W_LEVELS, 2, N_("Níveis dos pesos"), -1 },
        { "paint.weight_smooth", N_("Suavizar pesos"), op_weights, can_weights, ARGS_W_SMOOTH, 2, N_("Suavizar pesos"), -1 },
        { "paint.weight_limit_total", N_("Limitar total"), op_weights, can_weights, ARGS_W_LIMIT, 1, N_("Limitar total"), -1 },
        { "paint.weight_set", N_("Definir peso"), op_weights, can_weights, ARGS_W_SET, 1, N_("Definir peso"), -1 },
        { "curves.select_all", N_("Selecionar guias"), op_curves_select, can_curves, ARGS_SELECT_ALL, 1, N_("Selecionar guias"), -1 },
        { "curves.select_random", N_("Selecionar guias ao acaso"), op_curves_select, can_curves, ARGS_C_RANDOM, 2, N_("Selecionar guias ao acaso"), -1 },
    };
    for (size_t i = 0; i < sizeof ops / sizeof ops[0]; i++) op_register(&ops[i]);
}

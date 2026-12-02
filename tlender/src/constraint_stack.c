#include "constraint_stack.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "action.h"
#include "anim.h"
#include "duplicate.h"
#include "i18n.h"
#include "rig.h"

// ---------------------------------------------------------------------------
// Add Constraint menu
// ---------------------------------------------------------------------------

static const int GROUP_TYPES[CONG_COUNT][12] = {
    [CONG_MOTION_TRACKING] = { CON_CAMERA_SOLVER, 0 },
    [CONG_TRANSFORM] = { CON_COPY_LOCATION, CON_COPY_ROTATION, CON_COPY_SCALE, CON_COPY_TRANSFORMS, CON_LIMIT_DISTANCE,
                         CON_LIMIT_LOCATION, CON_LIMIT_ROTATION, CON_LIMIT_SCALE, CON_MAINTAIN_VOLUME, CON_TRANSFORMATION, 0 },
    [CONG_TRACKING] = { CON_DAMPED_TRACK, CON_IK, CON_LOCKED_TRACK, CON_SPLINE_IK, CON_STRETCH_TO, CON_TRACK_TO, 0 },
    [CONG_RELATIONSHIP] = { CON_ACTION, CON_ARMATURE, CON_CHILD_OF, 0 },
};

const char* constraint_group_name(int group) {
    static const char* const names[CONG_COUNT] = { N_("Rastreamento de movimento"), N_("Transformação"), N_("Rastreamento"),
                                                   N_("Relação") };
    return group >= 0 && group < CONG_COUNT ? names[group] : "";
}

int constraint_group_of(int type) {
    for (int g = 0; g < CONG_COUNT; g++)
        for (int k = 0; GROUP_TYPES[g][k]; k++)
            if (GROUP_TYPES[g][k] == type) return g;
    return -1;
}

int constraint_group_types(int group, bool object, int* out, int cap) {
    if (group < 0 || group >= CONG_COUNT) return 0;
    int n = 0;
    for (int k = 0; GROUP_TYPES[group][k]; k++) {
        int t = GROUP_TYPES[group][k];
        if (object && !constraint_allowed_on_object(t)) continue;
        if (!object && t == CON_CAMERA_SOLVER) continue; // objects only (here)
        if (n < cap) out[n] = t;
        n++;
    }
    return n < cap ? n : cap;
}

// ---------------------------------------------------------------------------
// The stack of an owner
// ---------------------------------------------------------------------------

static Bone* owner_bone(Scene* s, ConOwnerRef o) {
    if (o.object < 0 || o.object >= s->object_count || o.bone < 0) return NULL;
    Armature* a = object_armature(s, &s->objects[o.object]);
    return a && o.bone < a->bone_count ? &a->bones[o.bone] : NULL;
}

static Armature* owner_armature(Scene* s, ConOwnerRef o) {
    return o.object >= 0 && o.object < s->object_count ? object_armature(s, &s->objects[o.object]) : NULL;
}

// Indices in Scene.rig.ocons of an object's constraints, in order
static int ocon_list(const Scene* s, int object, int* idx) { return rig_ocons_of(s, object, idx, TL_BONE_MAX_CONSTRAINTS); }

int con_stack_count(const Scene* s, ConOwnerRef o) {
    if (o.bone >= 0) {
        Bone* b = owner_bone((Scene*)s, o);
        return b ? b->con_count : 0;
    }
    if (o.object < 0 || o.object >= s->object_count) return 0;
    int idx[TL_BONE_MAX_CONSTRAINTS];
    return ocon_list(s, o.object, idx);
}

BoneConstraint* con_stack_get(Scene* s, ConOwnerRef o, int pos) {
    if (pos < 0) return NULL;
    if (o.bone >= 0) {
        Bone* b = owner_bone(s, o);
        return b && pos < b->con_count ? &b->cons[pos] : NULL;
    }
    if (o.object < 0 || o.object >= s->object_count) return NULL;
    int idx[TL_BONE_MAX_CONSTRAINTS];
    int n = ocon_list(s, o.object, idx);
    return pos < n ? &s->rig.ocons[idx[pos]].c : NULL;
}

static void refresh(Scene* s, ConOwnerRef o) {
    Armature* a = owner_armature(s, o);
    rig_touch(s);
    rig_mark_dirty(s);
    if (a) armature_update(a);
    scene_update_world(s);
}

static bool name_taken(Scene* s, ConOwnerRef o, int skip, const char* name) {
    int n = con_stack_count(s, o);
    for (int i = 0; i < n; i++)
        if (i != skip && strcmp(con_stack_get(s, o, i)->name, name) == 0) return true;
    return false;
}

bool con_stack_rename(Scene* s, ConOwnerRef o, int pos, const char* name) {
    BoneConstraint* c = con_stack_get(s, o, pos);
    if (!c || !name || !name[0]) return false;
    char want[sizeof c->name];
    snprintf(want, sizeof want, "%s", name);
    char out[sizeof c->name];
    snprintf(out, sizeof out, "%s", want);
    for (int k = 1; name_taken(s, o, pos, out) && k < 1000; k++) { // "Name.001", as Blender
        char base[sizeof c->name];
        snprintf(base, sizeof base, "%s", want);
        size_t len = strlen(base);
        if (len > 4 && base[len - 4] == '.' && base[len - 3] >= '0' && base[len - 3] <= '9') base[len - 4] = 0;
        base[sizeof base - 5] = 0;
        snprintf(out, sizeof out, "%s.%03d", base, k);
    }
    memcpy(c->name, out, sizeof c->name);
    return true;
}

// Object constraints: a copy of c on object obj, at its stack's end; -1 when full. Then into place after `after`.
static int ocon_copy(Scene* s, int obj, const BoneConstraint* c, int after) {
    int k = rig_ocon_add(s, obj, c->type);
    if (k < 0) return -1;
    s->rig.ocons[k].c = *c;
    ConOwnerRef o = { obj, -1 };
    int pos = con_stack_count(s, o) - 1;
    con_stack_rename(s, o, pos, c->name); // unique among the object's
    while (after >= 0 && pos > after + 1) {
        int idx[TL_BONE_MAX_CONSTRAINTS];
        ocon_list(s, obj, idx);
        rig_ocon_move(s, idx[pos], -1);
        pos--;
    }
    return pos;
}

int con_stack_add(Scene* s, ConOwnerRef o, int type) {
    int pos = -1;
    if (o.bone >= 0) {
        Bone* b = owner_bone(s, o);
        if (!b) return -1;
        pos = bone_constraint_add(b, type);
    } else {
        if (o.object < 0 || o.object >= s->object_count || !constraint_allowed_on_object(type)) return -1;
        if (rig_ocon_add(s, o.object, type) >= 0) pos = con_stack_count(s, o) - 1;
    }
    if (pos >= 0) refresh(s, o);
    return pos;
}

// Drivers and keys address a constraint by its place in the stack ("con2", "con2.head_tail"): when constraints move,
// they follow. map[old place] = new place, -1 removed.
// "con<k>..." of an old place rewritten to its new one; false when that constraint is gone (the path is left alone).
static bool path_remap(char* prop, size_t cap, const int* map, int count) {
    if (strncmp(prop, "con", 3) != 0 || prop[3] < '0' || prop[3] > '9') return true;
    char* end = NULL;
    long k = strtol(prop + 3, &end, 10);
    if ((*end && *end != '.') || k < 0 || k >= count || map[k] == k) return true;
    if (map[k] < 0) return false;
    char tail[TL_CURVE_PROP_LEN];
    snprintf(tail, sizeof tail, "%s", end);
    snprintf(prop, cap, "con%d%s", map[k], tail);
    return true;
}

static void paths_remap(Scene* s, ConOwnerRef o, const int* map, int count) {
    const char* bone = "";
    if (o.bone >= 0) {
        Bone* b = owner_bone(s, o);
        if (!b) return;
        bone = b->name;
    }
    for (int d = s->rig.driver_count - 1; d >= 0; d--) {
        Driver* r = &s->rig.drivers[d];
        for (int v = 0; v < r->var_count; v++)
            for (int t = 0; t < 2; t++) {
                DriverTarget* tg = &r->vars[v].t[t];
                if (tg->object != o.object || tg->channel != CH_PROP || strcmp(tg->bone, bone) != 0) continue;
                // a variable that read a removed constraint reads nothing: the driver says so
                if (!path_remap(tg->prop, sizeof tg->prop, map, count))
                    snprintf(tg->prop, sizeof tg->prop, "con%d", TL_BONE_MAX_CONSTRAINTS);
            }
        if (r->object != o.object || r->channel != CH_PROP || strcmp(r->bone, bone) != 0) continue;
        if (!path_remap(r->prop, sizeof r->prop, map, count)) rig_driver_remove(s, d);
    }
    if (o.object < 0 || o.object >= s->object_count) return;
    const Object* ob = &s->objects[o.object];
    for (int l = 0; l < s->layer_count && l < TL_MAX_ANIM_LAYERS; l++) {
        bool seen = false;
        for (int k = 0; k < l; k++) seen = seen || ob->layer_action[k] == ob->layer_action[l];
        Action* act = seen ? NULL : scene_action(s, ob->layer_action[l]);
        if (!act) continue;
        for (int c = act->curve_count - 1; c >= 0; c--) {
            FCurve* f = &act->curves[c];
            if (f->channel != CH_PROP || strcmp(f->bone, bone) != 0) continue;
            char was[TL_CURVE_PROP_LEN];
            snprintf(was, sizeof was, "%s", f->prop);
            if (!path_remap(f->prop, sizeof f->prop, map, count)) action_remove_curve(act, c);
            else if (strcmp(was, f->prop) != 0) action_touch(act);
        }
    }
    rig_touch(s);
}

static void move_one(Scene* s, ConOwnerRef o, int pos, int dir) {
    int count = con_stack_count(s, o);
    if (pos < 0 || pos >= count || pos + dir < 0 || pos + dir >= count) return;
    if (o.bone >= 0) {
        bone_constraint_move(owner_bone(s, o), pos, dir);
    } else {
        int idx[TL_BONE_MAX_CONSTRAINTS];
        ocon_list(s, o.object, idx);
        rig_ocon_move(s, idx[pos], dir);
    }
    int map[TL_BONE_MAX_CONSTRAINTS];
    for (int i = 0; i < count; i++) map[i] = i == pos ? pos + dir : i == pos + dir ? pos : i;
    paths_remap(s, o, map, count);
}

static int move_to(Scene* s, ConOwnerRef o, int pos, int to) {
    int n = con_stack_count(s, o);
    if (to < 0) to = 0;
    if (to > n - 1) to = n - 1;
    while (pos < to) move_one(s, o, pos, 1), pos++;
    while (pos > to) move_one(s, o, pos, -1), pos--;
    return pos;
}

static void remove_at(Scene* s, ConOwnerRef o, int pos) {
    int count = con_stack_count(s, o);
    if (pos < 0 || pos >= count) return;
    if (o.bone >= 0) {
        bone_constraint_remove(owner_bone(s, o), pos);
    } else {
        int idx[TL_BONE_MAX_CONSTRAINTS];
        ocon_list(s, o.object, idx);
        rig_ocon_remove(s, idx[pos]);
    }
    int map[TL_BONE_MAX_CONSTRAINTS];
    for (int i = 0; i < count; i++) map[i] = i < pos ? i : i == pos ? -1 : i - 1;
    paths_remap(s, o, map, count);
}

// Apply: the owner's matrix with only this constraint on (Blender's BKE_constraint_apply_for_pose / _for_object: the
// constraint alone on the owner's own transform), then the constraint goes and the channels take that matrix; the
// owner's other constraints act on top of it again.
static bool apply(Scene* s, ConOwnerRef o, int pos) {
    int n = con_stack_count(s, o);
    bool was[TL_BONE_MAX_CONSTRAINTS];
    for (int i = 0; i < n; i++) {
        BoneConstraint* c = con_stack_get(s, o, i);
        was[i] = c->enabled;
        c->enabled = i == pos;
    }
    refresh(s, o);
    mat4 m;
    Armature* a = owner_armature(s, o);
    if (o.bone >= 0) m = a->bones[o.bone].pose; // armature space
    else m = object_matrix(&s->objects[o.object]);
    // the others stay off while the channels are set (they act on top, after)
    remove_at(s, o, pos);
    refresh(s, o);
    if (o.bone >= 0) armature_set_pose_matrix(a, o.bone, m);
    else object_set_world_matrix(&s->objects[o.object], m);
    for (int i = 0, j = 0; i < n; i++) {
        if (i == pos) continue;
        con_stack_get(s, o, j++)->enabled = was[i];
    }
    refresh(s, o);
    return true;
}

static BoneConstraint s_clip;
static bool s_clip_ready;

bool con_clipboard_ready(void) { return s_clip_ready; }

int con_stack_op(Scene* s, ConOwnerRef o, int pos, int op, int arg) {
    int n = con_stack_count(s, o);
    if (op == CONOP_PASTE) {
        if (!s_clip_ready || (o.bone < 0 && !constraint_allowed_on_object(s_clip.type))) return -1;
        int at;
        if (o.bone >= 0) {
            Bone* b = owner_bone(s, o);
            at = b ? bone_constraint_copy_to(b, &s_clip) : -1;
        } else {
            at = o.object >= 0 && o.object < s->object_count ? ocon_copy(s, o.object, &s_clip, -1) : -1;
        }
        if (at >= 0) refresh(s, o);
        return at;
    }
    BoneConstraint* c = con_stack_get(s, o, pos);
    if (!c) return -1;
    int result = 1;
    switch (op) {
    case CONOP_APPLY: apply(s, o, pos); return 1;
    case CONOP_DUPLICATE:
        if (o.bone >= 0) {
            result = bone_constraint_duplicate(owner_bone(s, o), pos);
            if (result >= 0) { // the copy goes in the middle: the ones after it moved down one
                int map[TL_BONE_MAX_CONSTRAINTS];
                for (int i = 0; i < n; i++) map[i] = i < result ? i : i + 1;
                paths_remap(s, o, map, n);
            }
        } else {
            BoneConstraint copy = *c; // the array may grow
            result = ocon_copy(s, o.object, &copy, pos);
        }
        break;
    case CONOP_COPY_TO_SELECTED: {
        BoneConstraint copy = *c;
        int copied = 0;
        if (o.bone >= 0) {
            Armature* a = owner_armature(s, o);
            for (int i = 0; i < a->bone_count; i++)
                if (i != o.bone && a->bones[i].select && bone_constraint_copy_to(&a->bones[i], &copy) >= 0) copied++;
        } else {
            for (int i = 0; i < s->object_count; i++)
                if (i != o.object && s->objects[i].selected && ocon_copy(s, i, &copy, -1) >= 0) copied++;
        }
        result = copied;
        break;
    }
    case CONOP_MOVE_FIRST: result = move_to(s, o, pos, 0); break;
    case CONOP_MOVE_LAST: result = move_to(s, o, pos, n - 1); break;
    case CONOP_MOVE_TO: result = move_to(s, o, pos, arg); break;
    case CONOP_DELETE: remove_at(s, o, pos); break;
    case CONOP_COPY:
        s_clip = *c;
        s_clip_ready = true;
        return 1;
    default: return -1;
    }
    if (result >= 0) refresh(s, o);
    return result;
}

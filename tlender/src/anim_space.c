#include "anim_space.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animtools.h"
#include "autorig.h"
#include "channel_set.h"
#include "charmap.h"
#include "constraint_stack.h"
#include "i18n.h"
#include "rig.h"

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

static mat4 inv(mat4 m) {
    mat4 r;
    return mat4_inverse(m, &r) ? r : mat4_identity();
}

static float mat_err(mat4 a, mat4 b) {
    static const int idx[12] = { 0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14 };
    float e = 0.0f;
    for (int i = 0; i < 12; i++) e = fmaxf(e, fabsf(a.m[idx[i]] - b.m[idx[i]]));
    return e;
}

static int find_object(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

static bool valid_control(Scene* s, int object, int bone) {
    if (object < 0 || object >= s->object_count) return false;
    if (bone < 0) return true;
    const Armature* a = anim_object_armature(s, object);
    return a && bone < a->bone_count && s->objects[object].type == OBJ_ARMATURE;
}

static const char* bone_name(Scene* s, int object, int bone) {
    if (bone < 0) return "";
    const Armature* a = anim_object_armature(s, object);
    return a && bone < a->bone_count ? a->bones[bone].name : "";
}

static int cmp_int(const void* x, const void* y) {
    int a = *(const int*)x, b = *(const int*)y;
    return (a > b) - (a < b);
}

static int sort_unique(int* v, int n) {
    if (n <= 1) return n;
    qsort(v, (size_t)n, sizeof *v, cmp_int);
    int m = 1;
    for (int i = 1; i < n; i++)
        if (v[i] != v[m - 1]) v[m++] = v[i];
    return m;
}

static bool has_frame(const int* v, int n, int f) {
    for (int i = 0; i < n; i++)
        if (v[i] == f) return true;
    return false;
}

const char* as_frames_name(int mode) {
    static const char* const names[AS_FRAMES_COUNT] = { N_("Todo quadro"), N_("Só nas keys"), N_("A cada N quadros") };
    return names[mode >= 0 && mode < AS_FRAMES_COUNT ? mode : 0];
}

AsRange as_range(int start, int end, int frames, int step, int layer) {
    AsRange r = { start, end < start ? start : end, frames, step < 1 ? 1 : step, layer < 0 ? 0 : layer };
    return r;
}

// ---------------------------------------------------------------------------
// The transform curves of a control (every layer)
// ---------------------------------------------------------------------------

typedef struct Curves {
    FCurve** c;
    Action** act;
    int n, cap;
} Curves;

typedef struct CurvesCtx {
    Curves* out;
    int bone;
} CurvesCtx;

static void curves_fn(Scene* s, const AnimCurveRef* r, void* u) {
    (void)s;
    CurvesCtx* x = u;
    if (r->bone != x->bone || !r->curve || r->curve->channel == CH_PROP) return;
    Curves* l = x->out;
    if (l->n == l->cap) {
        int cap = l->cap ? l->cap * 2 : 16;
        FCurve** c = realloc(l->c, sizeof *c * (size_t)cap);
        if (!c) return;
        l->c = c;
        Action** a = realloc(l->act, sizeof *a * (size_t)cap);
        if (!a) return;
        l->act = a;
        l->cap = cap;
    }
    l->c[l->n] = r->curve;
    l->act[l->n] = r->action;
    l->n++;
}

static Curves control_curves(Scene* s, int object, int bone) {
    Curves l = { 0 };
    AnimFilter f;
    memset(&f, 0, sizeof f);
    f.selected_only = false;
    f.layer = -1;
    f.all_bones = true;
    f.object = object;
    CurvesCtx x = { &l, bone };
    anim_each_curve(s, &f, curves_fn, &x);
    return l;
}

static void curves_free(Curves* l) {
    free(l->c);
    free(l->act);
    memset(l, 0, sizeof *l);
}

// Every transform curve of the control has a key at frame (and there is one).
static bool keyed_at(Scene* s, int object, int bone, int frame) {
    Curves l = control_curves(s, object, bone);
    bool all = l.n > 0;
    for (int i = 0; i < l.n && all; i++)
        if (fcurve_find_key(l.c[i], (float)frame) < 0) all = false;
    curves_free(&l);
    return all;
}

// The frames around a range keep their values: the curves get a key there without changing their shape.
static void protect_bounds(Scene* s, int object, int bone, int before, int after) {
    Curves l = control_curves(s, object, bone);
    for (int i = 0; i < l.n; i++) {
        bool a = at_smart_key_curve(l.c[i], (float)before);
        bool b = at_smart_key_curve(l.c[i], (float)after);
        if (a || b) action_touch(l.act[i]);
    }
    curves_free(&l);
}

// Keys strictly inside [start, end] that are not in keep go away (a bake every N frames).
static void delete_keys_except(Scene* s, int object, int bone, int start, int end, const int* keep, int nkeep) {
    Curves l = control_curves(s, object, bone);
    for (int i = 0; i < l.n; i++) {
        FCurve* c = l.c[i];
        if (c->lock) continue;
        bool changed = false;
        for (int k = c->count - 1; k >= 0; k--) {
            float f = c->keys[k].frame;
            int fi = (int)lroundf(f);
            if (f < (float)start - 0.01f || f > (float)end + 0.01f) continue;
            if (fabsf(f - (float)fi) < 0.01f && has_frame(keep, nkeep, fi)) continue;
            fcurve_delete_key(c, k);
            changed = true;
        }
        if (changed) {
            fcurve_handles_recalc(c);
            action_touch(l.act[i]);
        }
    }
    curves_free(&l);
}

static int push_keys_of(Scene* s, int object, int bone, int start, int end, int* out, int n, int cap) {
    Curves l = control_curves(s, object, bone);
    for (int i = 0; i < l.n; i++)
        for (int k = 0; k < l.c[i]->count && n < cap; k++) {
            float f = l.c[i]->keys[k].frame;
            int fi = (int)lroundf(f);
            if (fi >= start && fi <= end && !has_frame(out, n, fi)) out[n++] = fi;
        }
    curves_free(&l);
    return n;
}

// The object (and bone) a constraint targets, -1.
static int con_target(Scene* s, int object, const BoneConstraint* c, int* tbone) {
    *tbone = -1;
    int to = c->target_obj[0] ? find_object(s, c->target_obj) : object;
    if (to < 0) return -1;
    if (c->target[0]) {
        const Armature* a = anim_object_armature(s, to);
        *tbone = a ? armature_find_bone(a, c->target) : -1;
    }
    return to;
}

int as_frames_of(Scene* s, int object, int bone, const AsRange* r, bool with_targets, int* out, int cap) {
    if (!r || cap <= 0 || !valid_control(s, object, bone)) return 0;
    int n = 0;
    if (r->frames == AS_FRAMES_EVERY) {
        for (int f = r->start; f <= r->end && n < cap; f++) out[n++] = f;
        return n;
    }
    if (r->frames == AS_FRAMES_STEP) {
        int step = r->step < 1 ? 1 : r->step;
        for (int f = r->start; f <= r->end && n < cap; f += step) out[n++] = f;
        if (n < cap) out[n++] = r->end;
        return sort_unique(out, n);
    }
    out[n++] = r->start;
    if (n < cap) out[n++] = r->end;
    n = push_keys_of(s, object, bone, r->start, r->end, out, n, cap);
    if (with_targets) {
        ConOwnerRef ow = { object, bone };
        int nc = con_stack_count(s, ow);
        for (int i = 0; i < nc; i++) {
            const BoneConstraint* c = con_stack_get(s, ow, i);
            int tb, to = c ? con_target(s, object, c, &tb) : -1;
            if (to < 0 || (to == object && tb == bone)) continue;
            n = push_keys_of(s, to, tb, r->start, r->end, out, n, cap);
        }
    }
    return sort_unique(out, n);
}

// ---------------------------------------------------------------------------
// World matrices
// ---------------------------------------------------------------------------

mat4 as_control_world(const Scene* s, int object, int bone) {
    const Object* o = &s->objects[object];
    mat4 w = object_matrix(o);
    if (bone < 0) return w;
    const Armature* a = anim_object_armature((Scene*)s, object);
    if (!a || bone >= a->bone_count) return w;
    return mat4_mul(w, a->bones[bone].pose);
}

void as_evaluate(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
}

static mat4 chan_matrix(const Bone* b) {
    float q[4] = { b->quat[0], b->quat[1], b->quat[2], b->quat[3] };
    quat_normalize(q);
    return mat4_mul(mat4_translate(b->loc), mat4_mul(mat4_from_quat(q), mat4_scale(b->scale)));
}

float as_put_world(Scene* s, int object, int bone, int frame, mat4 world, int layer) {
    if (!valid_control(s, object, bone)) return -1.0f;
    float err = 1e30f;
    as_evaluate(s, frame);
    for (int it = 0; it < 8; it++) {
        int k;
        if (bone >= 0) {
            Armature* a = anim_object_armature(s, object);
            Bone* b = &a->bones[bone];
            mat4 arm_w = object_matrix(&s->objects[object]);
            // The constraints' effect on the bone, as a matrix in front of its FK pose (exact for Child Of, iterated else)
            mat4 fk = armature_local_to_pose(a, bone, chan_matrix(b));
            mat4 d = mat4_mul(b->pose, inv(fk));
            mat4 want = mat4_mul(inv(arm_w), world);
            armature_set_pose_matrix(a, bone, mat4_mul(inv(d), want));
            k = anim_key_bone(s, object, bone, (float)frame, KEY_ALL, layer, 0);
        } else {
            object_set_world_matrix(&s->objects[object], world);
            k = anim_key_object(s, object, (float)frame, KEY_ALL, layer, 0);
        }
        if (k < 0) return -1.0f;
        as_evaluate(s, frame);
        err = mat_err(as_control_world(s, object, bone), world);
        if (err < 1e-6f) break;
    }
    return err;
}

mat4 as_mirror_world(const Scene* s, int object, int bone, mat4 world) {
    mat4 m = mat4_scale(v3(-1.0f, 1.0f, 1.0f));
    if (bone < 0) return mat4_mul(m, mat4_mul(world, m));
    mat4 arm_w = object_matrix(&s->objects[object]);
    mat4 local = mat4_mul(inv(arm_w), world);
    return mat4_mul(arm_w, mat4_mul(m, mat4_mul(local, m)));
}

// ---------------------------------------------------------------------------
// Constant keys of a property (a space's influence or value) on the base layer
// ---------------------------------------------------------------------------

static void key_constant(Scene* s, int object, const char* bone, const char* prop, float value, int frame) {
    anim_key_prop(s, object, bone, prop, value, (float)frame, 0);
    Action* act = anim_object_action(s, object, 0, false);
    FCurve* c = act ? action_find_curve(act, bone, CH_PROP, prop) : NULL;
    int k = c ? fcurve_find_key(c, (float)frame) : -1;
    if (k >= 0) {
        c->keys[k].interp = INTERP_CONSTANT;
        action_touch(act);
    }
}

// ---------------------------------------------------------------------------
// Spaces
// ---------------------------------------------------------------------------

#define AS_MAX_CON 32

static int childofs(Scene* s, int object, int bone, int* pos, int cap) {
    ConOwnerRef ow = { object, bone };
    int n = 0, nc = con_stack_count(s, ow);
    for (int i = 0; i < nc && n < cap; i++) {
        const BoneConstraint* c = con_stack_get(s, ow, i);
        if (c && c->type == CON_CHILD_OF) pos[n++] = i;
    }
    return n;
}

// A Child Of points at the space: same object (own armature as "") and bone.
static bool childof_is(const Scene* s, int object, int bone, const BoneConstraint* c, const AsSpace* sp) {
    const char* own = s->objects[object].name;
    const char* want = sp->kind == AS_SPACE_WORLD ? AS_WORLD_EMPTY : sp->object;
    const char* tobj = c->target_obj;
    if (bone >= 0) { // the own armature by name or ""
        if (tobj[0] && strcmp(tobj, own) == 0) tobj = "";
        if (want[0] && strcmp(want, own) == 0) want = "";
    }
    const char* wbone = sp->kind == AS_SPACE_WORLD ? "" : sp->bone;
    return strcmp(tobj, want) == 0 && strcmp(c->target, wbone) == 0;
}

static bool ieq(const char* a, const char* b) {
    for (; *a && *b; a++, b++) {
        char x = *a >= 'A' && *a <= 'Z' ? (char)(*a + 32) : *a, y = *b >= 'A' && *b <= 'Z' ? (char)(*b + 32) : *b;
        if (x != y) return false;
    }
    return *a == *b;
}

static int root_bone(const Armature* a) {
    if (a->charmap) {
        int r = charmap_bone(a, a->charmap, CR_ROOT);
        if (r >= 0) return r;
    }
    for (int i = 0; i < a->bone_count; i++) {
        const char* n = a->bones[i].name;
        if (ieq(n, "root") || ieq(n, "root_ctrl") || ieq(n, "c_root") || ieq(n, "c_root_master.x"))
            return i;
    }
    for (int i = 0; i < a->bone_count; i++)
        if (a->bones[i].parent < 0) return i;
    return -1;
}

static int hips_bone(const Armature* a) {
    if (a->charmap) {
        int r = charmap_bone(a, a->charmap, CR_HIPS);
        if (r >= 0) return r;
    }
    static const char* const names[] = { "hips", "pelvis", "torso", "c_traj", "mixamorig:Hips", "hip", "c_root.x" };
    for (size_t k = 0; k < sizeof names / sizeof names[0]; k++)
        for (int i = 0; i < a->bone_count; i++)
            if (ieq(a->bones[i].name, names[k])) return i;
    return -1;
}

static bool space_listed(const AsSpace* l, int n, const AsSpace* sp) {
    for (int i = 0; i < n; i++)
        if (l[i].kind == sp->kind && strcmp(l[i].object, sp->object) == 0 && strcmp(l[i].bone, sp->bone) == 0 &&
            strcmp(l[i].prop, sp->prop) == 0 && l[i].value == sp->value)
            return true;
    return false;
}

AsSpace as_space_toward(const Scene* s, int object, int tobject, int tbone) {
    AsSpace sp;
    memset(&sp, 0, sizeof sp);
    sp.kind = AS_SPACE_TARGET;
    if (tobject < 0 || tobject >= s->object_count) return sp;
    bool own = tobject == object && tbone >= 0;
    snprintf(sp.object, sizeof sp.object, "%s", own ? "" : s->objects[tobject].name);
    const char* bn = tbone >= 0 ? bone_name((Scene*)s, tobject, tbone) : "";
    snprintf(sp.bone, sizeof sp.bone, "%s", bn);
    if (bn[0] && !own) snprintf(sp.label, sizeof sp.label, "%s / %s", s->objects[tobject].name, bn);
    else snprintf(sp.label, sizeof sp.label, "%s", bn[0] ? bn : s->objects[tobject].name);
    return sp;
}

int as_space_list(Scene* s, int object, int bone, AsSpace* out, int cap) {
    if (!valid_control(s, object, bone) || cap <= 0) return 0;
    int n = 0;
    const char* bn = bone_name(s, object, bone);
    if (bone >= 0 && rig_prop_find(s, object, bn, "Space") >= 0) { // the auto-rig's space property
        char names[8][32];
        int k = autorig_space_names(s, object, bn, "Space", names, 8);
        for (int i = 0; i < k && n < cap; i++) {
            AsSpace* sp = &out[n++];
            memset(sp, 0, sizeof *sp);
            sp->kind = AS_SPACE_PROP;
            snprintf(sp->prop, sizeof sp->prop, "Space");
            sp->value = (float)i;
            snprintf(sp->label, sizeof sp->label, "%s", TR(names[i]));
        }
        if (k > 0) return n;
    }
    AsSpace sp;
    memset(&sp, 0, sizeof sp);
    sp.kind = AS_SPACE_PARENT;
    snprintf(sp.label, sizeof sp.label, "%s", bone >= 0 ? TR("Padrão (o pai no rig)") : TR("Padrão (o pai)"));
    if (n < cap) out[n++] = sp;
    sp.kind = AS_SPACE_WORLD;
    snprintf(sp.label, sizeof sp.label, "%s", TR("Mundo"));
    if (n < cap) out[n++] = sp;
    if (bone >= 0) {
        const Armature* a = anim_object_armature(s, object);
        int r = root_bone(a), h = hips_bone(a);
        if (r >= 0 && r != bone && n < cap) {
            sp = as_space_toward(s, object, object, r);
            snprintf(sp.label, sizeof sp.label, TR("Raiz (%s)"), a->bones[r].name);
            out[n++] = sp;
        }
        if (h >= 0 && h != bone && h != r && n < cap) {
            sp = as_space_toward(s, object, object, h);
            snprintf(sp.label, sizeof sp.label, TR("Quadril (%s)"), a->bones[h].name);
            out[n++] = sp;
        }
    }
    int pos[AS_MAX_CON], nc = childofs(s, object, bone, pos, AS_MAX_CON);
    ConOwnerRef ow = { object, bone };
    for (int i = 0; i < nc && n < cap; i++) {
        const BoneConstraint* c = con_stack_get(s, ow, pos[i]);
        if (strcmp(c->target_obj, AS_WORLD_EMPTY) == 0) continue;
        int tb, to = con_target(s, object, c, &tb);
        if (to < 0) continue;
        sp = as_space_toward(s, object, to, tb);
        if (!space_listed(out, n, &sp)) out[n++] = sp;
    }
    return n;
}

int as_space_active(Scene* s, int object, int bone, const AsSpace* list, int n) {
    if (!valid_control(s, object, bone)) return -1;
    const char* bn = bone_name(s, object, bone);
    for (int i = 0; i < n; i++)
        if (list[i].kind == AS_SPACE_PROP) {
            int p = rig_prop_find(s, object, bn, list[i].prop);
            if (p >= 0 && fabsf(s->rig.props[p].value - list[i].value) < 0.5f) return i;
        }
    int pos[AS_MAX_CON], nc = childofs(s, object, bone, pos, AS_MAX_CON);
    ConOwnerRef ow = { object, bone };
    const BoneConstraint* best = NULL;
    for (int i = 0; i < nc; i++) {
        const BoneConstraint* c = con_stack_get(s, ow, pos[i]);
        if (c->enabled && c->influence >= 0.5f && (!best || c->influence > best->influence)) best = c;
    }
    for (int i = 0; i < n; i++) {
        if (!best && list[i].kind == AS_SPACE_PARENT) return i;
        if (best && (list[i].kind == AS_SPACE_WORLD || list[i].kind == AS_SPACE_TARGET) && childof_is(s, object, bone, best, &list[i]))
            return i;
    }
    return -1;
}

// The empty the World space follows (at the origin, never animated), made when missing.
static int world_empty(Scene* s) {
    int e = find_object(s, AS_WORLD_EMPTY);
    if (e >= 0) return e;
    int n0 = s->object_count, active = s->active;
    bool* sel = malloc((size_t)(n0 ? n0 : 1));
    for (int i = 0; sel && i < n0; i++) sel[i] = s->objects[i].selected;
    e = scene_add_empty(s, v3(0, 0, 0));
    for (int i = 0; sel && i < n0; i++) s->objects[i].selected = sel[i];
    free(sel);
    s->active = active;
    if (e < 0) return -1;
    scene_rename_object(s, e, AS_WORLD_EMPTY);
    s->objects[e].selected = false;
    s->objects[e].empty_size = 0.25f;
    return e;
}

// The world matrix of a space's target as now evaluated.
static mat4 target_world(Scene* s, int object, const BoneConstraint* c) {
    int tb, to = con_target(s, object, c, &tb);
    if (to < 0) return mat4_identity();
    return as_control_world(s, to, tb);
}

// A new Child Of toward the space, off (influence 0), with the inverse that keeps the control where it is at the
// current evaluation when it turns on. Returns its position, -1.
static int add_childof(Scene* s, int object, int bone, const AsSpace* sp) {
    ConOwnerRef ow = { object, bone };
    mat4 w = as_control_world(s, object, bone);
    mat4 chan;
    if (bone >= 0) chan = chan_matrix(&anim_object_armature(s, object)->bones[bone]);
    else chan = object_local_matrix(&s->objects[object]);
    int pos = con_stack_add(s, ow, CON_CHILD_OF);
    BoneConstraint* c = pos >= 0 ? con_stack_get(s, ow, pos) : NULL;
    if (!c) return -1;
    snprintf(c->target_obj, sizeof c->target_obj, "%s", sp->kind == AS_SPACE_WORLD ? AS_WORLD_EMPTY : sp->object);
    snprintf(c->target, sizeof c->target, "%s", sp->kind == AS_SPACE_WORLD ? "" : sp->bone);
    char name[64];
    snprintf(name, sizeof name, "Space %s", sp->kind == AS_SPACE_WORLD ? "World" : sp->bone[0] ? sp->bone : sp->object);
    con_stack_rename(s, ow, pos, name);
    c = con_stack_get(s, ow, pos);
    c->enabled = true;
    c->influence = 0.0f;
    c->owner_space = CON_SPACE_LOCAL; // the space replaces the parent: world = target * inverse * channels
    c->target_space = CON_SPACE_WORLD;
    c->childof.channels = CHILDOF_ALL;
    c->childof.set_inverse = false;
    c->childof.inverse = mat4_mul(inv(target_world(s, object, c)), mat4_mul(w, inv(chan)));
    rig_touch(s);
    rig_mark_dirty(s);
    return pos;
}

typedef struct SpaceState {
    float infl[AS_MAX_CON]; // the Child Ofs' influences (in `childofs` order)
    float prop;
} SpaceState;

static void space_state(Scene* s, int object, int bone, const AsSpace* to, SpaceState* st) {
    int pos[AS_MAX_CON], nc = childofs(s, object, bone, pos, AS_MAX_CON);
    ConOwnerRef ow = { object, bone };
    for (int i = 0; i < nc; i++) st->infl[i] = con_stack_get(s, ow, pos[i])->influence;
    st->prop = 0.0f;
    if (to->kind == AS_SPACE_PROP) {
        int p = rig_prop_find(s, object, bone_name(s, object, bone), to->prop);
        if (p >= 0) st->prop = s->rig.props[p].value;
    }
}

// The control's world at each frame of fr (n of them), recorded before a change.
static mat4* record(Scene* s, int object, int bone, const int* fr, int n) {
    mat4* w = malloc(sizeof *w * (size_t)(n ? n : 1));
    if (!w) return NULL;
    for (int i = 0; i < n; i++) {
        as_evaluate(s, fr[i]);
        w[i] = as_control_world(s, object, bone);
    }
    return w;
}

// Keys the frames to their recorded worlds; the bounds (first and last, when bounds) only when they changed or miss a key.
static int put_all(Scene* s, int object, int bone, const int* fr, const mat4* w, int n, bool bounds, int layer, AsReport* rep) {
    int keyed = 0;
    float worst = 0.0f;
    for (int i = 0; i < n; i++) {
        bool bound = bounds && (i == 0 || i == n - 1);
        if (bound) {
            as_evaluate(s, fr[i]);
            if (mat_err(as_control_world(s, object, bone), w[i]) < 1e-5f && keyed_at(s, object, bone, fr[i])) continue;
        }
        float e = as_put_world(s, object, bone, fr[i], w[i], layer);
        if (e < 0.0f) break;
        worst = fmaxf(worst, e);
        if (!bound) keyed++;
    }
    if (rep) {
        rep->frames = keyed;
        rep->worst_error = worst;
    }
    return keyed;
}

// frames F of a range plus the frame before and after it (first and last), sorted. Caller frees.
static int* frames_with_bounds(Scene* s, int object, int bone, const AsRange* r, bool with_targets, int* count) {
    int cap = r->end - r->start + 3;
    int* fr = malloc(sizeof *fr * (size_t)(cap + 2));
    if (!fr) return NULL;
    int n = as_frames_of(s, object, bone, r, with_targets, fr + 1, cap);
    fr[0] = r->start - 1;
    fr[n + 1] = r->end + 1;
    *count = n + 2;
    return fr;
}

int as_space_switch(Scene* s, int object, int bone, const AsSpace* to, const AsRange* r, AsReport* rep) {
    if (rep) memset(rep, 0, sizeof *rep);
    if (!to || !r || !valid_control(s, object, bone) || r->end < r->start) return 0;
    int saved = s->frame_current, n = 0;
    int* fr = frames_with_bounds(s, object, bone, r, false, &n);
    if (!fr) return 0;
    mat4* w = record(s, object, bone, fr, n);
    SpaceState before, after;
    as_evaluate(s, r->start - 1);
    space_state(s, object, bone, to, &before);
    as_evaluate(s, r->end + 1);
    space_state(s, object, bone, to, &after);
    if (!w) {
        free(fr);
        return 0;
    }
    protect_bounds(s, object, bone, r->start - 1, r->end + 1);
    const char* bn = bone_name(s, object, bone);
    char bname[TL_NAME_LEN];
    snprintf(bname, sizeof bname, "%s", bn);
    if (to->kind == AS_SPACE_PROP) {
        key_constant(s, object, bname, to->prop, before.prop, r->start - 1);
        key_constant(s, object, bname, to->prop, to->value, r->start);
        key_constant(s, object, bname, to->prop, after.prop, r->end + 1);
    } else {
        int pos[AS_MAX_CON], nc = childofs(s, object, bone, pos, AS_MAX_CON);
        ConOwnerRef ow = { object, bone };
        int target = -1;
        if (to->kind != AS_SPACE_PARENT) {
            if (to->kind == AS_SPACE_WORLD && world_empty(s) < 0) {
                free(fr);
                free(w);
                return 0;
            }
            for (int i = 0; i < nc && target < 0; i++)
                if (childof_is(s, object, bone, con_stack_get(s, ow, pos[i]), to)) target = i;
            if (target < 0 && nc < AS_MAX_CON) {
                as_evaluate(s, r->start);
                int p = add_childof(s, object, bone, to);
                if (p >= 0) {
                    before.infl[nc] = after.infl[nc] = 0.0f;
                    pos[nc] = p;
                    target = nc++;
                }
            }
            if (target < 0) {
                free(fr);
                free(w);
                return 0;
            }
        }
        for (int i = 0; i < nc; i++) {
            char prop[16];
            snprintf(prop, sizeof prop, "con%d", pos[i]);
            key_constant(s, object, bname, prop, before.infl[i], r->start - 1);
            key_constant(s, object, bname, prop, i == target ? 1.0f : 0.0f, r->start);
            key_constant(s, object, bname, prop, after.infl[i], r->end + 1);
        }
        rig_touch(s);
        rig_mark_dirty(s);
    }
    int keyed = put_all(s, object, bone, fr, w, n, true, r->layer, rep);
    free(fr);
    free(w);
    as_evaluate(s, saved);
    return keyed;
}

// ---------------------------------------------------------------------------
// Temporary space
// ---------------------------------------------------------------------------

static bool is_locator_con(const BoneConstraint* c) {
    return (c->type == CON_COPY_TRANSFORMS || c->type == CON_DAMPED_TRACK) && strncmp(c->target_obj, "LOC_", 4) == 0;
}

bool as_temp_space_on(const Scene* s, int object, int bone) { return at_locator_of(s, object, bone) >= 0; }

// Deletes an object keeping the others' selection and the active one (indices after li move down by one).
static void delete_object(Scene* s, int li) {
    int n = s->object_count;
    bool* sel = malloc((size_t)n);
    if (!sel) return;
    for (int i = 0; i < n; i++) sel[i] = s->objects[i].selected, s->objects[i].selected = i == li;
    int active = s->active;
    scene_delete_selected(s, NULL, 0);
    for (int i = 0, j = 0; i < n; i++) {
        if (i == li) continue;
        if (j < s->object_count) s->objects[j].selected = sel[i];
        j++;
    }
    s->active = active == li ? -1 : (active > li ? active - 1 : active);
    free(sel);
}

static int temp_space_back(Scene* s, int object, int bone, const AsRange* r) {
    if (r->frames == AS_FRAMES_EVERY) return at_bake_from_locator(s, object, bone, r->start, r->end);
    int li = at_locator_of(s, object, bone);
    if (li < 0) return 0;
    int cap = 2 * (r->end - r->start + 3);
    int* fr = malloc(sizeof *fr * (size_t)cap);
    if (!fr) return 0;
    int n = as_frames_of(s, object, bone, r, false, fr, cap);
    if (r->frames == AS_FRAMES_KEYS) n = sort_unique(fr, push_keys_of(s, li, -1, r->start, r->end, fr, n, cap)); // the locator's keys
    mat4* w = record(s, object, bone, fr, n);
    if (!w) {
        free(fr);
        return 0;
    }
    ConOwnerRef ow = { object, bone };
    int nc = con_stack_count(s, ow);
    for (int i = nc - 1; i >= 0; i--) {
        const BoneConstraint* c = con_stack_get(s, ow, i);
        if (c && is_locator_con(c) && find_object(s, c->target_obj) == li) {
            con_stack_op(s, ow, i, CONOP_DELETE, 0);
            break;
        }
    }
    delete_object(s, li);
    if (li < object) object--;
    rig_touch(s);
    rig_mark_dirty(s);
    if (r->frames == AS_FRAMES_STEP) delete_keys_except(s, object, bone, r->start, r->end, fr, n);
    int keyed = put_all(s, object, bone, fr, w, n, false, r->layer, NULL);
    free(fr);
    free(w);
    return keyed;
}

int as_temp_space(Scene* s, int object, int bone, const AsRange* r, int space_object, int space_bone, bool aim) {
    if (!r || !valid_control(s, object, bone) || r->end < r->start) return 0;
    int saved = s->frame_current;
    if (as_temp_space_on(s, object, bone)) {
        int n = temp_space_back(s, object, bone, r);
        as_evaluate(s, saved);
        return n;
    }
    int cap = r->end - r->start + 3;
    int* fr = malloc(sizeof *fr * (size_t)cap);
    if (!fr) return 0;
    int n = as_frames_of(s, object, bone, r, false, fr, cap);
    float dist = 1.0f;
    if (bone >= 0) dist = fmaxf(0.2f, 2.0f * anim_object_armature(s, object)->bones[bone].length);
    int li = at_bake_to_locator(s, object, bone, r->start, r->end, aim, dist);
    if (li < 0) {
        free(fr);
        return 0;
    }
    if (r->frames != AS_FRAMES_EVERY) delete_keys_except(s, li, -1, r->start, r->end, fr, n);
    bool own = space_object == object && space_bone == bone;
    if (space_object >= 0 && space_object < s->object_count && space_object != li && !own) {
        // the locator in that control's space: it moves with it, keeping its world path on its keys
        int kcap = r->end - r->start + 3;
        int* kf = malloc(sizeof *kf * (size_t)kcap);
        AsRange kr = *r;
        kr.frames = AS_FRAMES_KEYS;
        int kn = kf ? as_frames_of(s, li, -1, &kr, false, kf, kcap) : 0;
        mat4* lw = kn ? record(s, li, -1, kf, kn) : NULL;
        AsSpace sp = as_space_toward(s, li, space_object, space_bone);
        int pos = lw ? add_childof(s, li, -1, &sp) : -1;
        ConOwnerRef ow = { li, -1 };
        BoneConstraint* c = pos >= 0 ? con_stack_get(s, ow, pos) : NULL;
        if (c) {
            c->influence = 1.0f;
            c->childof.inverse = mat4_identity();
            rig_touch(s);
            rig_mark_dirty(s);
            for (int i = 0; i < kn; i++) as_put_world(s, li, -1, kf[i], lw[i], 0);
        }
        free(lw);
        free(kf);
    }
    free(fr);
    as_evaluate(s, saved);
    return li + 1;
}

// ---------------------------------------------------------------------------
// World transform clipboard
// ---------------------------------------------------------------------------

void as_world_clip_free(AsWorldClip* clip) {
    if (!clip) return;
    free(clip->m);
    memset(clip, 0, sizeof *clip);
}

bool as_world_copy(Scene* s, int object, int bone, int start, int end, AsWorldClip* clip) {
    if (!clip) return false;
    as_world_clip_free(clip);
    if (!valid_control(s, object, bone) || end < start) return false;
    int saved = s->frame_current, n = end - start + 1;
    clip->m = malloc(sizeof *clip->m * (size_t)n);
    if (!clip->m) return false;
    for (int i = 0; i < n; i++) {
        as_evaluate(s, start + i);
        clip->m[i] = as_control_world(s, object, bone);
    }
    clip->count = n;
    clip->first = start;
    as_evaluate(s, saved);
    return true;
}

mat4 as_world_clip_at(const AsWorldClip* clip, const AsRange* r, int frame) {
    if (!clip || clip->count <= 0) return mat4_identity();
    int i = clip->count == 1 ? 0 : frame - r->start;
    if (i < 0) i = 0;
    if (i >= clip->count) i = clip->count - 1;
    return clip->m[i];
}

int as_world_paste(Scene* s, int object, int bone, const AsWorldClip* clip, const AsRange* r, bool mirror, AsReport* rep) {
    if (rep) memset(rep, 0, sizeof *rep);
    if (!clip || clip->count <= 0 || !r || !valid_control(s, object, bone)) return 0;
    int saved = s->frame_current, keyed = 0;
    if (r->start == r->end) { // one frame: a plain key there
        as_evaluate(s, r->start);
        mat4 w = as_world_clip_at(clip, r, r->start);
        if (mirror) w = as_mirror_world(s, object, bone, w);
        float e = as_put_world(s, object, bone, r->start, w, r->layer);
        if (e >= 0.0f) keyed = 1;
        if (rep) rep->frames = keyed, rep->worst_error = fmaxf(e, 0.0f);
        as_evaluate(s, saved);
        return keyed;
    }
    int n = 0;
    int* fr = frames_with_bounds(s, object, bone, r, false, &n);
    if (!fr) return 0;
    mat4* w = record(s, object, bone, fr, n);
    if (!w) {
        free(fr);
        return 0;
    }
    for (int i = 1; i < n - 1; i++) {
        as_evaluate(s, fr[i]);
        w[i] = as_world_clip_at(clip, r, fr[i]);
        if (mirror) w[i] = as_mirror_world(s, object, bone, w[i]);
    }
    protect_bounds(s, object, bone, r->start - 1, r->end + 1);
    if (r->frames == AS_FRAMES_STEP) delete_keys_except(s, object, bone, r->start, r->end, fr + 1, n - 2);
    keyed = put_all(s, object, bone, fr, w, n, true, r->layer, rep);
    free(fr);
    free(w);
    as_evaluate(s, saved);
    return keyed;
}

// ---------------------------------------------------------------------------
// Sticky
// ---------------------------------------------------------------------------

float as_sticky_weight(const AsRange* r, int ease_in, int ease_out, int frame) {
    float t;
    if (frame >= r->start && frame <= r->end) return 1.0f;
    if (frame < r->start && ease_in > 0 && frame >= r->start - ease_in) t = (float)(frame - (r->start - ease_in)) / (float)ease_in;
    else if (frame > r->end && ease_out > 0 && frame <= r->end + ease_out) t = (float)(r->end + ease_out - frame) / (float)ease_out;
    else return 0.0f;
    return t * t * (3.0f - 2.0f * t);
}

// From the animated world toward the held one by w (place and scale lerped, rotation slerped).
static mat4 blend_world(mat4 a, mat4 hold, float w, bool rotation) {
    vec3 la, lb, sa, sb;
    mat4 ra, rb;
    mat4_decompose(a, &la, &ra, &sa);
    mat4_decompose(hold, &lb, &rb, &sb);
    vec3 l = v3_add(v3_scale(la, 1.0f - w), v3_scale(lb, w));
    if (!rotation) return mat4_mul(mat4_translate(l), mat4_mul(ra, mat4_scale(sa)));
    float qa[4], qb[4], q[4];
    quat_from_mat4(ra, qa);
    quat_from_mat4(rb, qb);
    quat_slerp(qa, qb, w, q);
    quat_normalize(q);
    vec3 sc = v3_add(v3_scale(sa, 1.0f - w), v3_scale(sb, w));
    return mat4_mul(mat4_translate(l), mat4_mul(mat4_from_quat(q), mat4_scale(sc)));
}

// The sticky's frames [start - ease_in - 1, end + ease_out + 1] and their results (bounds: the recorded worlds).
static int sticky_plan(Scene* s, int object, int bone, const AsRange* r, int ein, int eout, int flags, int** fr_out, mat4** w_out) {
    if (ein < 0) ein = 0;
    if (eout < 0) eout = 0;
    int a = r->start - ein - 1, z = r->end + eout + 1, n = z - a + 1;
    int* fr = malloc(sizeof *fr * (size_t)n);
    if (!fr) return 0;
    for (int i = 0; i < n; i++) fr[i] = a + i;
    mat4* w = record(s, object, bone, fr, n);
    if (!w) {
        free(fr);
        return 0;
    }
    mat4 hold = w[r->start - a];
    for (int i = 1; i < n - 1; i++) w[i] = blend_world(w[i], hold, as_sticky_weight(r, ein, eout, fr[i]), (flags & AS_STICKY_ROTATION) != 0);
    *fr_out = fr;
    *w_out = w;
    return n;
}

int as_sticky(Scene* s, int object, int bone, const AsRange* r, int ease_in, int ease_out, int flags, AsReport* rep) {
    if (rep) memset(rep, 0, sizeof *rep);
    if (!r || !valid_control(s, object, bone) || r->end < r->start) return 0;
    int saved = s->frame_current;
    int* fr = NULL;
    mat4* w = NULL;
    int n = sticky_plan(s, object, bone, r, ease_in, ease_out, flags, &fr, &w);
    if (!n) return 0;
    protect_bounds(s, object, bone, fr[0], fr[n - 1]);
    int keyed = put_all(s, object, bone, fr, w, n, true, r->layer, rep);
    free(fr);
    free(w);
    as_evaluate(s, saved);
    return keyed;
}

int as_preview_sticky(Scene* s, int object, int bone, const AsRange* r, int ease_in, int ease_out, int flags, vec3* out, int* frames,
                      int cap) {
    if (!r || !valid_control(s, object, bone) || r->end < r->start) return 0;
    int saved = s->frame_current;
    int* fr = NULL;
    mat4* w = NULL;
    int n = sticky_plan(s, object, bone, r, ease_in, ease_out, flags, &fr, &w), k = 0;
    for (int i = 1; i < n - 1 && k < cap; i++, k++) {
        out[k] = v3(w[i].m[12], w[i].m[13], w[i].m[14]);
        if (frames) frames[k] = fr[i];
    }
    free(fr);
    free(w);
    as_evaluate(s, saved);
    return k;
}

int as_preview_paste(Scene* s, int object, int bone, const AsWorldClip* clip, const AsRange* r, bool mirror, vec3* out, int* frames,
                     int cap) {
    if (!clip || clip->count <= 0 || !r || !valid_control(s, object, bone)) return 0;
    int saved = s->frame_current, fcap = r->end - r->start + 3;
    int* fr = malloc(sizeof *fr * (size_t)fcap);
    if (!fr) return 0;
    int n = r->start == r->end ? (fr[0] = r->start, 1) : as_frames_of(s, object, bone, r, false, fr, fcap), k = 0;
    for (int i = 0; i < n && k < cap; i++, k++) {
        mat4 w = as_world_clip_at(clip, r, fr[i]);
        if (mirror) {
            as_evaluate(s, fr[i]);
            w = as_mirror_world(s, object, bone, w);
        }
        out[k] = v3(w.m[12], w.m[13], w.m[14]);
        if (frames) frames[k] = fr[i];
    }
    free(fr);
    if (mirror) as_evaluate(s, saved);
    return k;
}

// ---------------------------------------------------------------------------
// Smart bake
// ---------------------------------------------------------------------------

static bool bakeable(const BoneConstraint* c) {
    return c && c->type != CON_NONE && c->type != CON_IK && c->type != CON_SPLINE_IK && c->enabled;
}

bool as_has_bakeable(Scene* s, int object, int bone) {
    if (!valid_control(s, object, bone)) return false;
    ConOwnerRef ow = { object, bone };
    int nc = con_stack_count(s, ow);
    for (int i = 0; i < nc; i++)
        if (bakeable(con_stack_get(s, ow, i))) return true;
    return false;
}

int as_smart_bake(Scene* s, int object, int bone, const AsRange* r, AsReport* rep) {
    if (rep) memset(rep, 0, sizeof *rep);
    if (!r || !as_has_bakeable(s, object, bone) || r->end < r->start) return 0;
    int saved = s->frame_current, n = 0;
    int* fr = frames_with_bounds(s, object, bone, r, true, &n);
    if (!fr) return 0;
    mat4* w = record(s, object, bone, fr, n);
    if (!w) {
        free(fr);
        return 0;
    }
    ConOwnerRef ow = { object, bone };
    int pos[AS_MAX_CON], np = 0, nc = con_stack_count(s, ow);
    for (int i = 0; i < nc && np < AS_MAX_CON; i++)
        if (bakeable(con_stack_get(s, ow, i))) pos[np++] = i;
    float before[AS_MAX_CON], after[AS_MAX_CON];
    as_evaluate(s, r->start - 1);
    for (int i = 0; i < np; i++) before[i] = con_stack_get(s, ow, pos[i])->influence;
    as_evaluate(s, r->end + 1);
    for (int i = 0; i < np; i++) after[i] = con_stack_get(s, ow, pos[i])->influence;
    // Over the whole scene range the constraints go away (nothing outside to keep); over a part, the frames around it
    // keep their values
    bool whole = r->start <= s->frame_start && r->end >= s->frame_end;
    if (!whole) protect_bounds(s, object, bone, r->start - 1, r->end + 1);
    if (whole) {
        for (int i = np - 1; i >= 0; i--) {
            const BoneConstraint* c = con_stack_get(s, ow, pos[i]);
            char loc[TL_NAME_LEN] = "";
            if (is_locator_con(c)) snprintf(loc, sizeof loc, "%s", c->target_obj);
            con_stack_op(s, ow, pos[i], CONOP_DELETE, 0);
            int li = loc[0] ? find_object(s, loc) : -1;
            if (li >= 0) {
                delete_object(s, li);
                if (li < object) object--, ow.object = object;
            }
        }
    } else {
        char bname[TL_NAME_LEN];
        snprintf(bname, sizeof bname, "%s", bone_name(s, object, bone));
        for (int i = 0; i < np; i++) {
            char prop[16];
            snprintf(prop, sizeof prop, "con%d", pos[i]);
            key_constant(s, object, bname, prop, before[i], r->start - 1);
            key_constant(s, object, bname, prop, 0.0f, r->start);
            key_constant(s, object, bname, prop, after[i], r->end + 1);
        }
    }
    rig_touch(s);
    rig_mark_dirty(s);
    if (r->frames != AS_FRAMES_EVERY) delete_keys_except(s, object, bone, r->start, r->end, fr + 1, n - 2);
    int keyed = whole ? put_all(s, object, bone, fr + 1, w + 1, n - 2, false, r->layer, rep)
                      : put_all(s, object, bone, fr, w, n, true, r->layer, rep);
    free(fr);
    free(w);
    as_evaluate(s, saved);
    return keyed;
}

// ---------------------------------------------------------------------------
// Keying groups
// ---------------------------------------------------------------------------

static int key_group_of(int channel) {
    if (channel >= CH_LOC_X && channel <= CH_LOC_Z) return KEY_LOC;
    if (channel >= CH_SCALE_X && channel <= CH_SCALE_Z) return KEY_SCALE;
    return KEY_ROT;
}

static int key_item(Scene* s, const ChannelSetItem* it, int hint, float frame, int layer, int flags) {
    int o = it->object[0] ? find_object(s, it->object) : hint;
    if (o < 0 || o >= s->object_count) return 0;
    if (it->channel == CH_PROP) {
        int p = rig_prop_find(s, o, it->bone, it->prop);
        float v = p >= 0 ? s->rig.props[p].value : anim_prop_value(s, o, it->bone, it->prop, frame, 0.0f);
        return anim_key_prop(s, o, it->bone, it->prop, v, frame, layer) > 0 ? 1 : 0;
    }
    int r;
    if (it->bone[0]) {
        Armature* a = anim_object_armature(s, o);
        int b = a ? armature_find_bone(a, it->bone) : -1;
        if (b < 0) return 0;
        r = anim_key_bone(s, o, b, frame, it->channel == CHSET_ALL ? KEY_ALL : key_group_of(it->channel), layer, flags);
    } else if (it->channel == CHSET_ALL) {
        r = anim_key_object(s, o, frame, KEY_ALL, layer, flags);
    } else {
        r = anim_key_object_channels(s, o, frame, 1u << it->channel, layer, flags);
    }
    return r > 0 ? r : 0;
}

int as_keying_group_key(Scene* s, int set, int object_hint, float frame, int layer, int flags) {
    ChannelSet* cs = channel_set_get(s, set);
    if (!cs) return 0;
    int keys = 0;
    for (int i = 0; i < cs->count; i++) keys += key_item(s, &cs->items[i], object_hint, frame, layer, flags);
    return keys;
}

int as_keying_groups_after_key(Scene* s, int object, const char* bone, float frame, int layer, int flags) {
    if (!s->chsets || object < 0 || object >= s->object_count) return 0;
    if (!bone) bone = "";
    const char* oname = s->objects[object].name;
    int keys = 0, n = channel_set_count(s);
    for (int g = 0; g < n; g++) {
        ChannelSet* cs = channel_set_get(s, g);
        if (!cs || cs->kind != CHSET_KEYING_GROUP) continue;
        bool member = false;
        for (int i = 0; i < cs->count && !member; i++) {
            const ChannelSetItem* it = &cs->items[i];
            member = (!it->object[0] || strcmp(it->object, oname) == 0) && strcmp(it->bone, bone) == 0;
        }
        if (!member) continue;
        for (int i = 0; i < cs->count; i++) {
            const ChannelSetItem* it = &cs->items[i];
            bool same = (!it->object[0] || strcmp(it->object, oname) == 0) && strcmp(it->bone, bone) == 0;
            if (!same) keys += key_item(s, it, object, frame, layer, flags);
        }
    }
    return keys;
}

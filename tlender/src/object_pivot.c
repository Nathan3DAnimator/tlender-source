// Rotate and scale pivots apart from the origin (object_pivot.h, plan item MI31).
#include "object_pivot.h"

static mat4 rot_of(const Object* o) { return mat4_euler_xyz(o->rot); }

vec3 object_pivot_local(const Object* o, int which) {
    vec3 a = v3_add(o->loc, v3_add(o->rot_pivot, o->rot_pivot_t)); // no rotation or scale moves it
    if (which != OBJ_PIVOT_SCALE) return a;
    // the point sp: the scale part leaves it at sp + spt, then the rotation about rp
    vec3 q = v3_sub(v3_add(o->scale_pivot, o->scale_pivot_t), o->rot_pivot);
    return v3_add(a, mat4_mul_dir(rot_of(o), q));
}

vec3 object_pivot_world(const Object* o, int which) { return mat4_mul_point(o->parent_mat, object_pivot_local(o, which)); }

bool object_pivot_set_world(Object* o, int which, vec3 world) {
    mat4 pinv, rinv, rsinv;
    mat4 r = rot_of(o), rs = mat4_mul(r, mat4_scale(o->scale));
    if (!mat4_inverse(o->parent_mat, &pinv) || !mat4_inverse(r, &rinv)) return false;
    if ((which & OBJ_PIVOT_SCALE) && !mat4_inverse(rs, &rsinv)) return false;
    vec3 p = mat4_mul_point(pinv, world);
    // Moving rp by d changes the matrix by (R - I) d; rpt takes it back (the same for sp, spt and S).
    if (which & OBJ_PIVOT_ROTATE) {
        vec3 d = mat4_mul_dir(rinv, v3_sub(p, object_pivot_local(o, OBJ_PIVOT_ROTATE)));
        o->rot_pivot = v3_add(o->rot_pivot, d);
        o->rot_pivot_t = v3_add(o->rot_pivot_t, v3_sub(mat4_mul_dir(r, d), d));
    }
    if (which & OBJ_PIVOT_SCALE) {
        vec3 d = mat4_mul_dir(rsinv, v3_sub(p, object_pivot_local(o, OBJ_PIVOT_SCALE)));
        o->scale_pivot = v3_add(o->scale_pivot, d);
        o->scale_pivot_t = v3_add(o->scale_pivot_t, v3_sub(v3_mul(o->scale, d), d));
    }
    return true;
}

void object_pivot_bake(Object* o) {
    // loc += rpt + spt and rp -= spt keep the matrix and both pivots where they are in the world:
    // R (S (p - sp) + sp - rp + spt) + rp - spt + loc + rpt + spt is the matrix of before
    o->loc = v3_add(o->loc, v3_add(o->rot_pivot_t, o->scale_pivot_t));
    o->rot_pivot = v3_sub(o->rot_pivot, o->scale_pivot_t);
    o->rot_pivot_t = o->scale_pivot_t = v3(0, 0, 0);
}

void object_pivot_clear(Object* o) {
    if (!object_has_pivots(o)) return;
    // R S p - R S sp + R (sp + spt) - R rp + rp + rpt + loc: everything but R S p goes into the location
    mat4 r = rot_of(o);
    vec3 in = v3_sub(v3_add(o->scale_pivot, o->scale_pivot_t), v3_add(o->rot_pivot, v3_mul(o->scale, o->scale_pivot)));
    o->loc = v3_add(o->loc, v3_add(v3_add(o->rot_pivot, o->rot_pivot_t), mat4_mul_dir(r, in)));
    o->rot_pivot = o->rot_pivot_t = o->scale_pivot = o->scale_pivot_t = v3(0, 0, 0);
}

int object_center_pivot(Scene* s, int* skipped) {
    int done = 0, skip = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        const Mesh* m = object_has_mesh(o) ? object_eval_mesh(s, o) : NULL;
        if (!m || !m->vert_count) {
            skip++;
            continue;
        }
        vec3 c = v3_scale(v3_add(m->bmin, m->bmax), 0.5f); // Maya's: the center of the bounding box
        if (!object_pivot_set_world(o, OBJ_PIVOT_BOTH, mat4_mul_point(object_matrix(o), c))) {
            skip++;
            continue;
        }
        done++;
    }
    if (done) scene_update_world(s);
    if (skipped) *skipped = skip;
    return done;
}

int object_bake_pivot(Scene* s) {
    int done = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !o->visible || !object_has_pivots(o)) continue;
        object_pivot_bake(o);
        done++;
    }
    if (done) scene_update_world(s);
    return done;
}

int object_reset_pivot(Scene* s) {
    int done = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !o->visible || !object_has_pivots(o)) continue;
        object_pivot_clear(o);
        done++;
    }
    if (done) scene_update_world(s);
    return done;
}

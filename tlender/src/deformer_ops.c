#include "deformer_ops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "mod_deform.h"
#include "modifier.h"
#include "modifier_types.h"

static Modifier* dfo_mod(Scene* s, int index) { return index >= 0 && index < s->mods.count ? &s->mods.items[index] : NULL; }

// The other object's frame in the owner's space
static mat4 dfo_rel(const Scene* s, int owner, int other) {
    mat4 inv;
    if (!mat4_inverse(object_matrix(&s->objects[owner]), &inv)) inv = mat4_identity();
    return mat4_mul(inv, object_matrix(&s->objects[other]));
}

static bool dfo_object(const Scene* s, int owner, int other) { return other >= 0 && other < s->object_count && other != owner; }

bool deformer_bind_handle(Scene* s, int index, bool move_center) {
    Modifier* md = dfo_mod(s, index);
    if (!md || md->object < 0 || md->object >= s->object_count) return false;
    if (md->type == MOD_CLUSTER) {
        if (!dfo_object(s, md->object, md->cluster.object)) return false;
        md->cluster.bind = dfo_rel(s, md->object, md->cluster.object);
        md->cluster.bound = true;
    } else if (md->type == MOD_SOFT_MOD) {
        if (!dfo_object(s, md->object, md->softmod.object)) return false;
        md->softmod.bind = dfo_rel(s, md->object, md->softmod.object);
        md->softmod.bound = true;
        if (move_center) md->softmod.center = mat4_mul_point(md->softmod.bind, v3(0, 0, 0));
    } else {
        return false;
    }
    mods_touch(s);
    return true;
}

int deformer_handle_add(Scene* s, int index) {
    Modifier* md = dfo_mod(s, index);
    if (!md || (md->type != MOD_CLUSTER && md->type != MOD_SOFT_MOD)) return -1;
    int owner = md->object;
    if (owner < 0 || owner >= s->object_count || s->objects[owner].type != OBJ_MESH || s->objects[owner].mesh < 0) return -1;
    const Mesh* m = &s->meshes[s->objects[owner].mesh];
    // where the handle goes, in the owner's space
    vec3 at = v3_scale(v3_add(m->bmin, m->bmax), 0.5f);
    if (md->type == MOD_CLUSTER) {
        int g = dfm_group(m, md->cluster.vgroup);
        double sum[3] = { 0, 0, 0 }, wsum = 0.0;
        for (uint32_t v = 0; g != -2 && v < m->vert_count; v++) {
            double w = dfm_weight(m, g, md->cluster.invert_vgroup, v);
            sum[0] += w * m->co[v].x, sum[1] += w * m->co[v].y, sum[2] += w * m->co[v].z;
            wsum += w;
        }
        if (wsum > 1e-9) at = v3((float)(sum[0] / wsum), (float)(sum[1] / wsum), (float)(sum[2] / wsum));
    } else if (md->softmod.bound || v3_len(md->softmod.center) > 0.0f) {
        at = md->softmod.center;
    }
    int active = s->active;
    int count = s->object_count;
    bool* sel = malloc(sizeof *sel * (size_t)(count > 0 ? count : 1));
    for (int i = 0; sel && i < count; i++) sel[i] = s->objects[i].selected;
    int h = scene_add_empty(s, mat4_mul_point(object_matrix(&s->objects[owner]), at));
    if (h >= 0) {
        char name[sizeof s->objects[h].name];
        scene_unique_object_name(s, md->type == MOD_CLUSTER ? "ClusterHandle" : "SoftModHandle", name);
        snprintf(s->objects[h].name, sizeof s->objects[h].name, "%s", name);
        for (int i = 0; sel && i < count; i++) s->objects[i].selected = sel[i]; // the selection as it was
        s->objects[h].selected = false;
        s->active = active;
        scene_update_world(s);
        md = dfo_mod(s, index);
        if (md->type == MOD_CLUSTER) md->cluster.object = h;
        else md->softmod.object = h;
        deformer_bind_handle(s, index, true);
    }
    free(sel);
    return h;
}

bool deformer_bind_target(Scene* s, int index) {
    Modifier* md = dfo_mod(s, index);
    if (!md || md->type != MOD_PROXIMITY_WRAP || md->object < 0 || md->object >= s->object_count) return false;
    int t = md->proxwrap.target;
    if (!dfo_object(s, md->object, t) || s->objects[t].type != OBJ_MESH || s->objects[t].mesh < 0) return false;
    md->proxwrap.bind = dfo_rel(s, md->object, t);
    md->proxwrap.bound = true;
    mods_touch(s);
    return true;
}

static const Curve* dfo_curve(const Scene* s, int owner, int object) {
    return dfo_object(s, owner, object) ? object_curve_c(s, &s->objects[object]) : NULL;
}

bool deformer_wire_valid(const Scene* s, int index) {
    if (index < 0 || index >= s->mods.count || s->mods.items[index].type != MOD_WIRE) return false;
    const Modifier* md = &s->mods.items[index];
    const Curve* w = dfo_curve(s, md->object, md->wire.object);
    const Curve* b = dfo_curve(s, md->object, md->wire.base);
    if (!w || !b || w->spline_count != b->spline_count || w->spline_count <= 0) return false;
    for (int i = 0; i < w->spline_count; i++) {
        const CurveSpline *sw = &w->splines[i], *sb = &b->splines[i];
        if (sw->type != sb->type || sw->count != sb->count || sw->cyclic != sb->cyclic || sw->resolu != sb->resolu) return false;
    }
    return true;
}

int deformer_wire_base_add(Scene* s, int index) {
    Modifier* md = dfo_mod(s, index);
    if (!md || md->type != MOD_WIRE) return -1;
    int owner = md->object, wire = md->wire.object;
    if (!dfo_curve(s, owner, wire)) return -1;
    int active = s->active, count = s->object_count;
    bool* sel = malloc(sizeof *sel * (size_t)(count > 0 ? count : 1));
    for (int i = 0; sel && i < count; i++) sel[i] = s->objects[i].selected;
    int b = scene_add_curve(s, CURVE_PRIM_BEZIER, s->objects[wire].loc);
    if (b >= 0) {
        Curve* dst = object_curve(s, &s->objects[b]);
        const Curve* src = object_curve_c(s, &s->objects[wire]);
        bool copied = false;
        if (dst && src) {
            curve_free(dst);
            copied = curve_copy(dst, src);
            if (copied) dst->revision++; // the copy as it is: recalculating the handles could move them by a rounding
        }
        const Object* wo = &s->objects[wire];
        Object* bo = &s->objects[b];
        bo->loc = wo->loc, bo->rot = wo->rot, bo->scale = wo->scale;
        bo->parent = wo->parent, bo->parent_type = wo->parent_type, bo->parent_inv = wo->parent_inv;
        memcpy(bo->parent_bone, wo->parent_bone, sizeof bo->parent_bone);
        bo->visible = false; // out of the way: it is the rest shape, the wire is the one to edit
        char base_name[sizeof bo->name], name[sizeof bo->name];
        snprintf(base_name, sizeof base_name, "%.*sBase", (int)(sizeof bo->name - 8), wo->name);
        scene_unique_object_name(s, base_name, name);
        snprintf(bo->name, sizeof bo->name, "%s", name);
        for (int i = 0; sel && i < count; i++) s->objects[i].selected = sel[i];
        bo->selected = false;
        s->active = active;
        scene_update_world(s);
        scene_update_curves(s);
        md = dfo_mod(s, index);
        md->wire.base = b;
        mods_touch(s);
        if (!copied) b = -1;
    }
    free(sel);
    return b;
}

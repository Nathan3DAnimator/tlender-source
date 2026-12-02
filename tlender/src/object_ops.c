// Object Mode operators on the selection (object_ops.h): Apply, Set Origin, Select Random, Select Mirror.
#include "object_ops.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "curve.h"
#include "mesh.h"
#include "mesh_ops.h"
#include "object_pivot.h"
#include "shapekey.h"

// The selected object's mesh when the operators can change it: a mesh object, alone on its mesh.
static Mesh* own_mesh(Scene* s, const Object* o) {
    if (o->type != OBJ_MESH || o->mesh < 0) return NULL;
    Mesh* m = &s->meshes[o->mesh];
    return m->used && m->refcount <= 1 ? m : NULL;
}

// The selected object's curve when the operators can change it: a curve object, alone on its curve.
static Curve* own_curve(Scene* s, const Object* o) {
    if (o->type != OBJ_CURVE || o->curve < 0 || o->curve >= s->curve_cap) return NULL;
    Curve* cu = &s->curves[o->curve];
    return cu->used && cu->refcount <= 1 ? cu : NULL;
}

// Every face turned over (a mirrored mesh: the winding follows the handedness), the selection kept.
static void flip_all_faces(Mesh* m) {
    bool* keep = m->vert_count ? malloc(m->vert_count * sizeof *keep) : NULL;
    if (keep) memcpy(keep, m->vsel, m->vert_count * sizeof *keep);
    mesh_select_all(m, true);
    mesh_flip_normals(m);
    if (keep) {
        memcpy(m->vsel, keep, m->vert_count * sizeof *keep);
        free(keep);
    } else {
        mesh_select_all(m, false);
    }
}

// The object's children keep their place: the object's matrix changed by the inverse of `data`, so their parent
// inverse takes `data`.
static void children_keep(Scene* s, int index, mat4 data) {
    for (int c = 0; c < s->object_count; c++) {
        Object* child = &s->objects[c];
        if (child->parent == index && child->parent_type == PARENT_OBJECT) child->parent_inv = mat4_mul(data, child->parent_inv);
    }
}

// The mesh's points through `data` (shape key offsets through its linear part), then the object's children keep
// their place: the object's matrix changed by the inverse of `data`, so their parent inverse takes `data`.
static void move_data(Scene* s, int index, Mesh* m, mat4 data) {
    for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = mat4_mul_point(data, m->co[v]);
    if (m->sk) {
        for (int k = 0; k < m->sk->count; k++) {
            ShapeKey* key = &m->sk->keys[k];
            bool moved = false; // keys that share their offsets (copy on write): moved once
            for (int e = 0; e < k && !moved; e++) moved = m->sk->keys[e].d == key->d;
            for (uint32_t i = 0; !moved && i < key->n; i++) key->d[i] = mat4_mul_dir(data, key->d[i]);
        }
        if (m->sk->orig)
            for (uint32_t v = 0; v < m->vert_count; v++) m->sk->orig[v] = mat4_mul_point(data, m->sk->orig[v]);
        m->sk->revision++;
    }
    if (mat4_det3(data) < 0.0f) flip_all_faces(m);
    mesh_rebuild(m);
    children_keep(s, index, data);
}

// The curve's points and handles through `data`. The radius of the points follows the size of `data` (the cube root
// of its volume, as Blender's Apply does) and, with props, the curve's extrude, bevel depth and offset too, so a
// bevelled curve keeps its thickness in the world under a uniform scale.
static void move_curve(Scene* s, int index, Curve* cu, mat4 data, bool props) {
    float k = cbrtf(fabsf(mat4_det3(data)));
    for (int i = 0; i < cu->spline_count; i++) {
        CurveSpline* sp = &cu->splines[i];
        for (int j = 0; j < sp->count; j++) {
            CurvePoint* pt = &sp->pts[j];
            pt->co = mat4_mul_point(data, pt->co);
            pt->h1 = mat4_mul_point(data, pt->h1);
            pt->h2 = mat4_mul_point(data, pt->h2);
            pt->radius *= k;
        }
    }
    if (props) {
        cu->extrude *= k;
        cu->bevel_depth *= k;
        cu->offset *= k;
    }
    curve_changed(cu);
    children_keep(s, index, data);
}

// MI31: an object with pivots goes through the operators of this file as its pivot-free equivalent (same matrix),
// and its pivots go back to the same places in the world afterwards. Objects without pivots: untouched.
typedef struct PivotsSaved {
    bool on;
    vec3 rot, scale;
} PivotsSaved;

static PivotsSaved pivots_take(Object* o) {
    PivotsSaved p = { object_has_pivots(o), { 0, 0, 0 }, { 0, 0, 0 } };
    if (!p.on) return p;
    p.rot = object_pivot_world(o, OBJ_PIVOT_ROTATE);
    p.scale = object_pivot_world(o, OBJ_PIVOT_SCALE);
    object_pivot_clear(o);
    return p;
}

static void pivots_put_back(Object* o, PivotsSaved p) {
    if (!p.on) return;
    object_pivot_set_world(o, OBJ_PIVOT_ROTATE, p.rot);
    object_pivot_set_world(o, OBJ_PIVOT_SCALE, p.scale);
}

int object_apply_transform(Scene* s, int parts, int* skipped) {
    int done = 0, skip = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        Mesh* m = own_mesh(s, o);
        Curve* cu = m ? NULL : own_curve(s, o);
        if (!m && !cu) {
            skip++;
            continue;
        }
        PivotsSaved pv = pivots_take(o);
        // The object's matrix with the applied parts reset, and what the mesh has to take for nothing to move:
        // before = after * data
        vec3 loc = parts & OBJ_APPLY_LOC ? v3(0, 0, 0) : o->loc;
        vec3 rot = parts & OBJ_APPLY_ROT ? v3(0, 0, 0) : o->rot;
        vec3 scale = parts & OBJ_APPLY_SCALE ? v3(1, 1, 1) : o->scale;
        mat4 before = mat4_trs(o->loc, o->rot, o->scale), after = mat4_trs(loc, rot, scale), inv;
        if (!mat4_inverse(after, &inv)) { // a scale of zero left on the object: nothing can be taken out of it
            pivots_put_back(o, pv);
            skip++;
            continue;
        }
        o->loc = loc;
        o->rot = rot;
        o->scale = scale;
        if (m) move_data(s, i, m, mat4_mul(inv, before));
        else move_curve(s, i, cu, mat4_mul(inv, before), true);
        pivots_put_back(o, pv);
        done++;
    }
    if (done) scene_update_world(s);
    if (skipped) *skipped = skip;
    return done;
}

// --- Centers -----------------------------------------------------------------------------------------------------

vec3 mesh_center_median(const Mesh* m) {
    double x = 0, y = 0, z = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) x += m->co[v].x, y += m->co[v].y, z += m->co[v].z;
    double n = m->vert_count ? (double)m->vert_count : 1.0;
    return v3((float)(x / n), (float)(y / n), (float)(z / n));
}

vec3 mesh_center_bounds(const Mesh* m) {
    if (!m->vert_count) return v3(0, 0, 0);
    vec3 lo = m->co[0], hi = m->co[0];
    for (uint32_t v = 1; v < m->vert_count; v++) {
        vec3 p = m->co[v];
        lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
        hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
    }
    return v3((lo.x + hi.x) * 0.5f, (lo.y + hi.y) * 0.5f, (lo.z + hi.z) * 0.5f);
}

// A curve's centers, over its control points and, in Bezier splines, their handles (what Blender's Set Origin uses).
static void curve_each_point(const Curve* cu, void (*fn)(void* user, vec3 p), void* user) {
    for (int i = 0; i < cu->spline_count; i++) {
        const CurveSpline* sp = &cu->splines[i];
        for (int j = 0; j < sp->count; j++) {
            fn(user, sp->pts[j].co);
            if (sp->type == CURVE_BEZIER) fn(user, sp->pts[j].h1), fn(user, sp->pts[j].h2);
        }
    }
}

typedef struct CurveCenter {
    double x, y, z;
    int n;
    vec3 lo, hi;
} CurveCenter;

static void curve_center_point(void* user, vec3 p) {
    CurveCenter* c = user;
    c->x += p.x, c->y += p.y, c->z += p.z;
    if (!c->n) c->lo = c->hi = p;
    c->lo = v3(fminf(c->lo.x, p.x), fminf(c->lo.y, p.y), fminf(c->lo.z, p.z));
    c->hi = v3(fmaxf(c->hi.x, p.x), fmaxf(c->hi.y, p.y), fmaxf(c->hi.z, p.z));
    c->n++;
}

vec3 curve_center_median(const Curve* cu) {
    CurveCenter c = { 0 };
    curve_each_point(cu, curve_center_point, &c);
    if (!c.n) return v3(0, 0, 0);
    return v3((float)(c.x / c.n), (float)(c.y / c.n), (float)(c.z / c.n));
}

vec3 curve_center_bounds(const Curve* cu) {
    CurveCenter c = { 0 };
    curve_each_point(cu, curve_center_point, &c);
    if (!c.n) return v3(0, 0, 0);
    return v3((c.lo.x + c.hi.x) * 0.5f, (c.lo.y + c.hi.y) * 0.5f, (c.lo.z + c.hi.z) * 0.5f);
}

// The faces as fans of triangles: fn(a, b, c) for each one.
typedef void (*TriFn)(void* user, vec3 a, vec3 b, vec3 c);
static void each_triangle(const Mesh* m, TriFn fn, void* user) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t start = m->face_start[f], n = m->face_size[f];
        for (uint32_t k = 1; k + 1 < n; k++)
            fn(user, m->co[m->loops[start]], m->co[m->loops[start + k]], m->co[m->loops[start + k + 1]]);
    }
}

typedef struct Mass {
    double x, y, z, w;
    vec3 ref; // volume: the apex of every tetrahedron
} Mass;

static void surface_tri(void* user, vec3 a, vec3 b, vec3 c) {
    Mass* s = user;
    double area = 0.5 * v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a)));
    s->x += area * (a.x + b.x + c.x) / 3.0;
    s->y += area * (a.y + b.y + c.y) / 3.0;
    s->z += area * (a.z + b.z + c.z) / 3.0;
    s->w += area;
}

static void volume_tri(void* user, vec3 a, vec3 b, vec3 c) {
    Mass* s = user;
    vec3 pa = v3_sub(a, s->ref), pb = v3_sub(b, s->ref), pc = v3_sub(c, s->ref);
    double vol = v3_dot(pa, v3_cross(pb, pc)) / 6.0; // signed: the faces of a closed mesh add up to its volume
    s->x += vol * (pa.x + pb.x + pc.x) / 4.0; // the tetrahedron's center, from the apex
    s->y += vol * (pa.y + pb.y + pc.y) / 4.0;
    s->z += vol * (pa.z + pb.z + pc.z) / 4.0;
    s->w += vol;
}

vec3 mesh_center_surface(const Mesh* m) {
    Mass s = { 0 };
    each_triangle(m, surface_tri, &s);
    if (s.w <= 1e-12) return mesh_center_median(m);
    return v3((float)(s.x / s.w), (float)(s.y / s.w), (float)(s.z / s.w));
}

vec3 mesh_center_volume(const Mesh* m) {
    Mass s = { 0 };
    s.ref = mesh_center_bounds(m); // near the mesh: small numbers
    each_triangle(m, volume_tri, &s);
    if (fabs(s.w) <= 1e-9) return mesh_center_surface(m); // open or flat: no volume to weigh
    return v3(s.ref.x + (float)(s.x / s.w), s.ref.y + (float)(s.y / s.w), s.ref.z + (float)(s.z / s.w));
}

int object_set_origin(Scene* s, int mode, int center, int* skipped) {
    int done = 0, skip = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        Mesh* m = own_mesh(s, o);
        Curve* cu = m ? NULL : own_curve(s, o);
        mat4 world = object_matrix(o), world_inv;
        if ((!m && !cu) || !mat4_inverse(world, &world_inv)) {
            skip++;
            continue;
        }
        PivotsSaved pv = pivots_take(o); // the same matrix: world_inv still holds
        vec3 c; // the new origin, in the mesh's space
        if (cu) { // a curve: its points (the centers of mass are the median, as in Blender); a 2D curve stays in its plane
            if (mode == OBJ_ORIGIN_TO_CURSOR) c = mat4_mul_point(world_inv, s->cursor);
            else c = center == OBJ_CENTER_BOUNDS && mode <= OBJ_ORIGIN_TO_GEOMETRY ? curve_center_bounds(cu) : curve_center_median(cu);
            if (!cu->is_3d) c.z = 0.0f;
            mat4 data = mat4_translate(v3(-c.x, -c.y, -c.z));
            if (mode != OBJ_ORIGIN_GEOMETRY_TO_ORIGIN) o->loc = mat4_mul_point(mat4_trs(o->loc, o->rot, o->scale), c);
            if (mode == OBJ_ORIGIN_GEOMETRY_TO_ORIGIN) { // the curve comes to the origin: the children are not asked to stay
                for (int a = 0; a < cu->spline_count; a++)
                    for (int b = 0; b < cu->splines[a].count; b++) {
                        CurvePoint* pt = &cu->splines[a].pts[b];
                        pt->co = mat4_mul_point(data, pt->co), pt->h1 = mat4_mul_point(data, pt->h1), pt->h2 = mat4_mul_point(data, pt->h2);
                    }
                curve_changed(cu);
            } else {
                move_curve(s, i, cu, data, false);
            }
            pivots_put_back(o, pv);
            done++;
            continue;
        }
        if (mode == OBJ_ORIGIN_TO_CURSOR) c = mat4_mul_point(world_inv, s->cursor);
        else if (mode == OBJ_ORIGIN_TO_MASS_SURFACE) c = mesh_center_surface(m);
        else if (mode == OBJ_ORIGIN_TO_MASS_VOLUME) c = mesh_center_volume(m);
        else c = center == OBJ_CENTER_BOUNDS ? mesh_center_bounds(m) : mesh_center_median(m);
        mat4 data = mat4_translate(v3(-c.x, -c.y, -c.z));
        if (mode == OBJ_ORIGIN_GEOMETRY_TO_ORIGIN) { // the mesh comes to the origin: the object's matrix is the same
            for (uint32_t v = 0; v < m->vert_count; v++) m->co[v] = mat4_mul_point(data, m->co[v]);
            if (m->sk && m->sk->orig)
                for (uint32_t v = 0; v < m->vert_count; v++) m->sk->orig[v] = mat4_mul_point(data, m->sk->orig[v]);
            mesh_rebuild(m);
        } else { // the origin goes to c: the object takes the offset (in its parent's space), the mesh loses it
            o->loc = mat4_mul_point(mat4_trs(o->loc, o->rot, o->scale), c);
            move_data(s, i, m, data);
        }
        pivots_put_back(o, pv);
        done++;
    }
    if (done) scene_update_world(s);
    if (skipped) *skipped = skip;
    return done;
}

// --- Separate -----------------------------------------------------------------------------------------------------

int object_separate(Scene* s, int index, int mode, int* made, int cap) {
    if (index < 0 || index >= s->object_count || s->objects[index].type != OBJ_MESH || s->objects[index].mesh < 0) return 0;
    int mi_src = s->objects[index].mesh;
    uint32_t* part = malloc(sizeof *part * ((size_t)s->meshes[mi_src].face_count + 1));
    if (!part) return -1;
    uint32_t n = mesh_separate_parts(&s->meshes[mi_src], mode, part);
    if (n < 2) {
        free(part);
        return 0;
    }
    int count = 0;
    // parts 1.. leave (the selection is part 1; materials and loose parts: all but the first)
    for (uint32_t k = n - 1; k >= 1; k--) {
        int mi = scene_alloc_mesh(s);
        if (mi < 0) break;
        if (!scene_reserve_objects(s, s->object_count + 1)) {
            mesh_free(&s->meshes[mi]);
            break;
        }
        Mesh* m = &s->meshes[mi_src]; // the arrays may have moved
        Mesh out;
        mesh_reset(&out);
        if (!mesh_separate_extract(m, part, k, &out)) {
            mesh_free(&out);
            mesh_free(&s->meshes[mi]);
            continue;
        }
        // the extracted faces left: the part numbers of the remaining faces shift down
        uint32_t w = 0;
        for (uint32_t f = 0; f < m->face_count + out.face_count && w < m->face_count; f++)
            if (part[f] != k) part[w++] = part[f];
        Mesh* dst = &s->meshes[mi];
        mesh_free(dst);
        *dst = out;
        dst->used = true;
        dst->refcount = 1;
        Object copy = s->objects[index];
        Object* o = scene_new_object(s, OBJ_MESH, copy.name, copy.loc);
        if (!o) break; // room was reserved above
        char name[sizeof o->name];
        memcpy(name, o->name, sizeof name);
        *o = copy;
        memcpy(o->name, name, sizeof name);
        o->mesh = mi;
        o->selected = false;
        if (made && count < cap) made[count] = s->object_count - 1;
        count++;
    }
    free(part);
    return count ? count : -1;
}

// --- Selection ----------------------------------------------------------------------------------------------------

static uint32_t next_random(uint32_t* state) { // xorshift32
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *state = x;
}

int object_select_random(Scene* s, float ratio, uint32_t seed, bool select) {
    uint32_t state = seed * 2654435761u + 0x9E3779B9u;
    if (!state) state = 1;
    for (int k = 0; k < 4; k++) next_random(&state); // near seeds apart
    int changed = 0;
    for (int i = 0; i < s->object_count; i++) {
        Object* o = &s->objects[i];
        if (!o->visible) continue;
        float r = (float)(next_random(&state) >> 8) / 16777216.0f; // [0, 1)
        if (r >= ratio || o->selected == select) continue;
        o->selected = select;
        changed++;
    }
    return changed; // the active object stays, as in Blender
}

int object_select_mirror(Scene* s, bool extend) {
    int n = s->object_count, found = 0, active = s->active;
    bool* now = n ? calloc((size_t)n, sizeof *now) : NULL;
    if (!now) return 0;
    for (int i = 0; i < n; i++) {
        const Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        char other[TL_NAME_LEN];
        bone_mirror_name(o->name, other, sizeof other);
        if (strcmp(other, o->name) == 0) continue; // no side in the name
        for (int k = 0; k < n; k++) {
            if (k == i || !s->objects[k].visible || strcmp(s->objects[k].name, other) != 0) continue;
            if (!now[k]) found++;
            now[k] = true;
            if (i == s->active) active = k;
            break;
        }
    }
    if (found) {
        for (int i = 0; i < n; i++) {
            Object* o = &s->objects[i];
            if (!o->visible) continue;
            o->selected = now[i] || (extend && o->selected);
        }
        s->active = active;
    }
    free(now);
    return found;
}

// --- Affect Only Origins ------------------------------------------------------------------------------------------

bool object_origin_follow(Scene* s, int index, mat4 before) {
    if (index < 0 || index >= s->object_count) return false;
    Object* o = &s->objects[index];
    Mesh* m = own_mesh(s, o);
    mat4 after = object_local_matrix(o), inv; // with pivots (MI31) too: the pivots stay on the object
    if (!m || !mat4_inverse(after, &inv)) return false;
    move_data(s, index, m, mat4_mul(inv, before)); // before = after * data: the world positions are the ones of before
    scene_update_world(s);
    return true;
}

// --- Group / Ungroup (Maya's Edit > Group, Ungroup; plan item MI24) -------------------------------------------------

int object_outliner_flat(const Scene* s, bool roots_only, int* out, int cap) {
    int n = 0;
    for (int pass = 0; pass < 2; pass++) // the cameras, then the rest
        for (int i = 0; i < s->object_count; i++) {
            const Object* o = &s->objects[i];
            if ((o->type == OBJ_CAMERA) != (pass == 0)) continue;
            if (roots_only && o->parent >= 0 && o->parent < s->object_count) continue;
            if (out && n < cap) out[n] = i;
            n++;
        }
    return n;
}

int object_reparent_drag(Scene* s, int child, int target, bool* cycle) {
    if (cycle) *cycle = false;
    if (child < 0 || child >= s->object_count || child == target || target >= s->object_count) return 0;
    bool group = s->objects[child].selected;
    int changed = 0;
    for (int i = 0; i < s->object_count; i++) {
        if (i != child && !(group && s->objects[i].selected)) continue;
        if (i == target) continue;
        if (target >= 0) {
            if (scene_set_parent(s, i, target, PARENT_OBJECT, NULL, PARENT_SET_OBJECT)) changed++;
            else if (cycle) *cycle = true;
        } else if (s->objects[i].parent >= 0) {
            scene_clear_parent(s, i, true);
            changed++;
        }
    }
    return changed;
}

int object_group(Scene* s) {
    int n = s->object_count, count = 0;
    bool* take = n ? calloc((size_t)n, sizeof *take) : NULL;
    if (!take) return -1;
    for (int i = 0; i < n; i++) { // the top of the selection: an object whose parent is selected too goes with it
        const Object* o = &s->objects[i];
        if (!o->selected || !o->visible) continue;
        if (o->parent >= 0 && o->parent < n && s->objects[o->parent].selected) continue;
        take[i] = true;
        count++;
    }
    if (!count) {
        free(take);
        return -1;
    }
    scene_update_world(s);
    int group = scene_add_empty(s, v3(0, 0, 0)); // at the world's origin, as Maya's group node
    if (group < 0) {
        free(take);
        return -1;
    }
    char name[TL_NAME_LEN];
    s->objects[group].name[0] = '\0'; // out of the way of its own new name
    scene_unique_object_name(s, "Group", name);
    memcpy(s->objects[group].name, name, sizeof name);
    for (int i = 0; i < n; i++)
        if (take[i]) scene_set_parent(s, i, group, PARENT_OBJECT, NULL, PARENT_SET_KEEP); // nothing moves
    free(take);
    scene_update_world(s);
    scene_select_only(s, group);
    return group;
}

int object_ungroup(Scene* s) {
    int n = s->object_count, groups = 0;
    bool* is_group = n ? calloc((size_t)n, sizeof *is_group) : NULL;
    char (*kids)[TL_NAME_LEN] = n ? malloc((size_t)n * sizeof *kids) : NULL;
    int nk = 0;
    if (!is_group || !kids) {
        free(is_group);
        free(kids);
        return 0;
    }
    scene_update_world(s);
    for (int i = 0; i < n; i++) { // a selected empty with children is a group
        if (!s->objects[i].selected || s->objects[i].type != OBJ_EMPTY) continue;
        for (int c = 0; c < n && !is_group[i]; c++) is_group[i] = s->objects[c].parent == i;
        groups += is_group[i];
    }
    for (int c = 0; groups && c < n; c++) { // the children leave where they are in the world, to the group's own parent
        int g = s->objects[c].parent;
        if (g < 0 || g >= n || !is_group[g]) continue;
        int up = s->objects[g].parent;
        scene_clear_parent(s, c, true);
        if (up >= 0 && up < n && !is_group[up]) scene_set_parent(s, c, up, PARENT_OBJECT, NULL, PARENT_SET_KEEP);
        memcpy(kids[nk++], s->objects[c].name, TL_NAME_LEN);
    }
    if (groups) {
        for (int i = 0; i < n; i++) s->objects[i].selected = is_group[i];
        int freed[4];
        scene_delete_selected(s, freed, 4); // empties: no mesh goes with them
        for (int i = 0; i < s->object_count; i++) { // the children become the selection
            Object* o = &s->objects[i];
            o->selected = false;
            for (int k = 0; k < nk && !o->selected; k++) o->selected = strcmp(o->name, kids[k]) == 0;
            if (o->selected) s->active = i;
        }
        scene_update_world(s);
    }
    free(is_group);
    free(kids);
    return groups;
}

// The Lattice object (lattice_object.h): a wire cage of control points kept as a mesh object.
#include "lattice_object.h"

#include <string.h>

#include "mesh.h"
#include "mod_ops.h"

static int clamp_points(int n) { return n < 1 ? 1 : n > LATTICE_MAX_POINTS ? LATTICE_MAX_POINTS : n; }

void lattice_build_mesh(Mesh* m, int nu, int nv, int nw) {
    nu = clamp_points(nu), nv = clamp_points(nv), nw = clamp_points(nw);
    for (int w = 0; w < nw; w++)
        for (int v = 0; v < nv; v++)
            for (int u = 0; u < nu; u++) {
                vec3 p;
                lattice_rest_point(u, v, w, nu, nv, nw, &p);
                mesh_add_vert(m, p);
            }
#define AT(u, v, w) ((uint32_t)((u) + (v) * nu + (w) * nu * nv))
    for (int w = 0; w < nw; w++)
        for (int v = 0; v < nv; v++)
            for (int u = 0; u < nu; u++) {
                if (u + 1 < nu) mesh_add_loose_edge(m, AT(u, v, w), AT(u + 1, v, w));
                if (v + 1 < nv) mesh_add_loose_edge(m, AT(u, v, w), AT(u, v + 1, w));
                if (w + 1 < nw) mesh_add_loose_edge(m, AT(u, v, w), AT(u, v, w + 1));
            }
#undef AT
    mesh_rebuild(m);
}

int lattice_object_add(Scene* s, vec3 at) {
    if (!scene_reserve_objects(s, s->object_count + 1)) return -1;
    int mi = scene_alloc_mesh(s);
    if (mi < 0) return -1;
    Mesh* m = &s->meshes[mi];
    lattice_build_mesh(m, 2, 2, 2);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Lattice", at);
    o->mesh = mi;
    o->lattice_u = o->lattice_v = o->lattice_w = 2;
    o->lattice_interp = (uint8_t)(LATTICE_BSPLINE | (LATTICE_BSPLINE << 2) | (LATTICE_BSPLINE << 4));
    int index = s->object_count - 1;
    scene_select_only(s, index);
    return index;
}

bool lattice_object_valid(const Scene* s, const Object* o) {
    if (!object_is_lattice(o) || o->mesh < 0) return false;
    return s->meshes[o->mesh].vert_count == (uint32_t)o->lattice_u * o->lattice_v * o->lattice_w;
}

bool lattice_object_resize(Scene* s, int object, int nu, int nv, int nw) {
    if (object < 0 || object >= s->object_count) return false;
    Object* o = &s->objects[object];
    if (!object_is_lattice(o) || o->mesh < 0) return false;
    Mesh* m = &s->meshes[o->mesh];
    if (m->refcount > 1 || m->vgroup_count || m->sk) return false;
    nu = clamp_points(nu), nv = clamp_points(nv), nw = clamp_points(nw);
    m->vert_count = m->loop_count = m->face_count = m->loose_count = 0; // the cage has only points and loose edges
    lattice_build_mesh(m, nu, nv, nw);
    o->lattice_u = (uint8_t)nu, o->lattice_v = (uint8_t)nv, o->lattice_w = (uint8_t)nw;
    return true;
}

int lattice_object_add_around(Scene* s, int object) {
    if (object < 0 || object >= s->object_count) return -1;
    const Object* src = &s->objects[object];
    if (!object_has_mesh(src)) return -1;
    const Mesh* m = &s->meshes[src->mesh];
    if (!m->vert_count) return -1;
    vec3 lo = m->co[0], hi = m->co[0];
    for (uint32_t v = 1; v < m->vert_count; v++) lo = v3_min(lo, m->co[v]), hi = v3_max(hi, m->co[v]);
    vec3 centre = v3_scale(v3_add(lo, hi), 0.5f), size = v3_scale(v3_sub(hi, lo), 1.1f);
    if (size.x < 1e-4f) size.x = 1e-4f;
    if (size.y < 1e-4f) size.y = 1e-4f;
    if (size.z < 1e-4f) size.z = 1e-4f;
    // the cage in the object's space, then in the world: its matrix is the object's times the box
    mat4 world = mat4_mul(object_matrix(src), mat4_mul(mat4_translate(centre), mat4_scale(size)));
    vec3 loc, scale;
    mat4 rot;
    mat4_decompose(world, &loc, &rot, &scale);
    int li = lattice_object_add(s, loc);
    if (li < 0) return -1;
    Object* o = &s->objects[li];
    o->rot = mat4_to_euler_xyz(rot);
    o->scale = scale;
    scene_update_world(s);
    return li;
}

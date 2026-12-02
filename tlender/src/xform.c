#include "xform.h"

#include "curve_edit.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "i18n.h"
#include "mesh.h"
#include "object_pivot.h"
#include "platform.h"
#include "pose_limits.h"
#include "rig.h"
#include "rig_euler.h"

// Where an object turns: its origin, or its rotate pivot when it has one (MI31; the same point without pivots).
static vec3 object_turn_point(const Object* o) {
    return object_has_pivots(o) ? object_pivot_world(o, OBJ_PIVOT_ROTATE) : object_world_pos(o);
}

enum { XK_NONE = 0, XK_OBJECTS, XK_MESH, XK_EDIT_BONES, XK_POSE, XK_CURVE };

const char* pivot_point_name(int pivot) {
    static const char* names[PIVOT_COUNT] = { N_("Centro da caixa delimitadora"), N_("Cursor 3D"),
                                              N_("Origens individuais"), N_("Ponto mediano"), N_("Elemento ativo"),
                                              N_("Centro pelo clique") };
    return pivot >= 0 && pivot < PIVOT_COUNT ? names[pivot] : "";
}

const char* transform_orientation_name(int orient) {
    static const char* names[ORIENT_COUNT] = { N_("Global"), N_("Local"), N_("Normal"), N_("Gimbal"),
                                               N_("Vista"),  N_("Cursor"), N_("Pai") };
    return orient >= 0 && orient < ORIENT_COUNT ? names[orient] : "";
}

// ---------------------------------------------------------------------------
// What moves
// ---------------------------------------------------------------------------

// Objects that move with a selected ancestor are not transformed themselves (Blender skips them too).
static bool object_moves(const Scene* s, int i) {
    const Object* o = &s->objects[i];
    if (!o->selected) return false;
    for (int p = o->parent, guard = 0; p >= 0 && p < s->object_count && guard <= s->object_count;
         p = s->objects[p].parent, guard++)
        if (s->objects[p].selected) return false;
    return true;
}

static int moving_objects(const Scene* s) {
    int n = 0;
    for (int i = 0; i < s->object_count; i++) n += object_moves(s, i) ? 1 : 0;
    return n;
}

static bool pose_selected(const Armature* a, int b) { return a->bones[b].select && armature_bone_visible(a, b); }

// Pose Mode moves the selected bones that have no selected ancestor (the others follow it).
static bool pose_bone_moves(const Armature* a, int b) {
    if (!pose_selected(a, b)) return false;
    for (int p = a->bones[b].parent, guard = 0; p >= 0 && p < a->bone_count && guard <= a->bone_count;
         p = a->bones[p].parent, guard++)
        if (pose_selected(a, p)) return false;
    return true;
}

// Edit Mode: the joints that move (1 head, 2 tail). A connected bone's head is its parent's tail: they move together.
static void edit_joint_flags(const Armature* a, uint8_t* f) {
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        f[b] = !armature_bone_visible(a, b) ? 0
                                            : (uint8_t)(((bone->select || bone->select_head) ? 1 : 0) |
                                                        ((bone->select || bone->select_tail) ? 2 : 0));
    }
    for (int pass = 0; pass < 2; pass++)
        for (int b = 0; b < a->bone_count; b++) {
            int p = a->bones[b].parent;
            if (!a->bones[b].connected || p < 0 || p >= a->bone_count) continue;
            if (f[p] & 2) f[b] |= 1;
            if (f[b] & 1) f[p] |= 2;
        }
}

static bool connected_head(const Armature* a, int b) {
    return a->bones[b].connected && a->bones[b].parent >= 0 && a->bones[b].parent < a->bone_count;
}

static Object* ctx_object(const XformCtx* c) {
    return c->object >= 0 && c->object < c->s->object_count ? &c->s->objects[c->object] : NULL;
}

static Mesh* ctx_mesh(const XformCtx* c) {
    Object* o = ctx_object(c);
    if (!o || c->mode != MODE_EDIT || o->type != OBJ_MESH || o->mesh < 0) return NULL;
    return &c->s->meshes[o->mesh];
}

static Armature* ctx_armature(const XformCtx* c, int mode) {
    Object* o = ctx_object(c);
    return o && c->mode == mode ? object_armature(c->s, o) : NULL;
}

static Curve* ctx_curve(const XformCtx* c) {
    Object* o = ctx_object(c);
    return o && c->mode == MODE_EDIT ? object_curve(c->s, o) : NULL;
}

// The parts of a curve point that move: a selected knot takes its handles along; a handle alone moves alone.
static uint8_t curve_moving_parts(const CurveSpline* sp, const CurvePoint* p) {
    if (p->hide) return 0;
    if (sp->type != CURVE_BEZIER) return (p->sel & CURVE_SEL_KNOT) ? CURVE_SEL_KNOT : 0;
    return (p->sel & CURVE_SEL_KNOT) ? CURVE_SEL_ALL : (uint8_t)(p->sel & (CURVE_SEL_H1 | CURVE_SEL_H2));
}

// ---------------------------------------------------------------------------
// Small matrix helpers (axes are world vectors, the columns of a 3x3)
// ---------------------------------------------------------------------------

static vec3 col(mat4 m, int i) { return v3(m.m[i * 4], m.m[i * 4 + 1], m.m[i * 4 + 2]); }

static vec3 safe_norm(vec3 v) {
    float l = v3_len(v);
    return l > 1e-12f ? v3_scale(v, 1.0f / l) : v;
}

static void matrix_axes(mat4 m, vec3 axes[3]) {
    for (int i = 0; i < 3; i++) axes[i] = safe_norm(col(m, i));
}

static void identity_axes(vec3 a[3]) {
    a[0] = v3(1, 0, 0);
    a[1] = v3(0, 1, 0);
    a[2] = v3(0, 0, 1);
}

static mat4 rotation_of(mat4 m) {
    mat4 r;
    mat4_decompose(m, NULL, &r, NULL);
    return r;
}

// Blender's createSpaceNormalTangent: Z the normal, X = Z x -tangent, Y = Z x X.
static bool space_normal_tangent(vec3 normal, vec3 tangent, vec3 axes[3]) {
    float l = v3_len(normal);
    if (l < 1e-12f) return false;
    vec3 z = v3_scale(normal, 1.0f / l);
    vec3 y = v3_scale(tangent, -1.0f);
    if (v3_len(y) < 1e-12f) y = v3(0, 0, 1);
    vec3 x = v3_cross(z, y);
    if (v3_len(x) < 1e-12f) return false;
    x = safe_norm(x);
    axes[0] = x;
    axes[1] = safe_norm(v3_cross(z, x));
    axes[2] = z;
    return true;
}

// Blender's createSpaceNormal: Z the normal, X level (Z x world Z, or world X x Z when vertical).
static bool space_normal(vec3 normal, vec3 axes[3]) {
    float l = v3_len(normal);
    if (l < 1e-12f) return false;
    vec3 z = v3_scale(normal, 1.0f / l);
    vec3 x = v3_cross(z, v3(0, 0, 1));
    if (v3_len(x) < 1e-12f) x = v3_cross(v3(1, 0, 0), z);
    x = safe_norm(x);
    axes[0] = x;
    axes[1] = safe_norm(v3_cross(z, x));
    axes[2] = z;
    return true;
}

// Euler XYZ (R = Rz * Ry * Rx) gimbal axes: X turned by Y and Z, Y by Z, Z the parent's.
static void euler_gimbal(vec3 e, vec3 axes[3]) {
    mat4 rz = mat4_rot_z(e.z), rzy = mat4_mul(rz, mat4_rot_y(e.y));
    axes[0] = col(rzy, 0);
    axes[1] = col(rz, 1);
    axes[2] = v3(0, 0, 1);
}

static void object_gimbal(const Scene* s, const Object* o, vec3 axes[3]) {
    euler_gimbal(o->rot, axes);
    if (o->parent < 0 || o->parent >= s->object_count) return;
    vec3 p[3];
    matrix_axes(object_matrix(&s->objects[o->parent]), p);
    for (int i = 0; i < 3; i++)
        axes[i] = safe_norm(v3_add(v3_add(v3_scale(p[0], axes[i].x), v3_scale(p[1], axes[i].y)), v3_scale(p[2], axes[i].z)));
}

// ---------------------------------------------------------------------------
// Mesh: vertex normals, face tangents, Normal orientation, islands
// ---------------------------------------------------------------------------

// Vertex normals weighted by the corner angles (Blender's).
static vec3* vertex_normals(const Mesh* m) {
    vec3* no = calloc(m->vert_count ? m->vert_count : 1, sizeof *no);
    if (!no) return NULL;
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 n = mesh_face_normal(m, f);
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            uint32_t v = m->loops[s + i];
            vec3 a = safe_norm(v3_sub(m->co[m->loops[s + (i + k - 1) % k]], m->co[v]));
            vec3 b = safe_norm(v3_sub(m->co[m->loops[s + (i + 1) % k]], m->co[v]));
            float d = clampf(v3_dot(a, b), -1.0f, 1.0f);
            no[v] = v3_add(no[v], v3_scale(n, acosf(d)));
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) no[v] = safe_norm(no[v]);
    return no;
}

// Blender's BM_face_calc_tangent_auto: a quad's longest pair of opposite edges, else its longest edge.
static vec3 face_tangent(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], k = m->face_size[f];
    const uint32_t* l = &m->loops[s];
    if (k == 4) {
        vec3 a = v3_add(v3_sub(m->co[l[2]], m->co[l[3]]), v3_sub(m->co[l[1]], m->co[l[0]]));
        vec3 b = v3_add(v3_sub(m->co[l[3]], m->co[l[0]]), v3_sub(m->co[l[2]], m->co[l[1]]));
        return safe_norm(v3_dot(a, a) < v3_dot(b, b) ? b : a);
    }
    float best = -1.0f;
    vec3 t = v3(0, 0, 0);
    for (uint32_t i = 0; i < k; i++) {
        vec3 d = v3_sub(m->co[l[(i + 1) % k]], m->co[l[i]]);
        if (v3_dot(d, d) > best) {
            best = v3_dot(d, d);
            t = d;
        }
    }
    return safe_norm(t);
}

// The face of a boundary edge and whether its loop runs a -> b.
static bool boundary_runs(const Mesh* m, uint32_t a, uint32_t b, bool* forward) {
    int found = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            uint32_t p = m->loops[s + i], q = m->loops[s + (i + 1) % k];
            if ((p == a && q == b) || (p == b && q == a)) {
                *forward = p == a;
                found++;
            }
        }
    }
    return found == 1;
}

enum { ORI_NONE = 0, ORI_VERT, ORI_EDGE, ORI_FACE };

// d by the inverse transpose of the 3x3 whose inverse is inv (normals).
static vec3 inverse_transpose(mat4 inv, vec3 d) {
    return v3(inv.m[0] * d.x + inv.m[1] * d.y + inv.m[2] * d.z, inv.m[4] * d.x + inv.m[5] * d.y + inv.m[6] * d.z,
              inv.m[8] * d.x + inv.m[9] * d.y + inv.m[10] * d.z);
}

// To world space: an edge's normal and direction by the object matrix (the normal made perpendicular to the edge);
// otherwise both by the inverse transpose (Blender's getTransformOrientation_ex; measured).
static bool orientation_to_world(int kind, vec3 normal, vec3 plane, mat4 model, vec3 axes[3]) {
    if (kind == ORI_NONE) return false;
    if (kind == ORI_EDGE) {
        normal = mat4_mul_dir(model, normal);
        plane = mat4_mul_dir(model, plane);
        float pp = v3_dot(plane, plane);
        if (pp > 1e-20f) normal = v3_sub(normal, v3_scale(plane, v3_dot(normal, plane) / pp));
    } else {
        mat4 inv;
        if (mat4_inverse(model, &inv)) {
            normal = inverse_transpose(inv, normal);
            plane = inverse_transpose(inv, plane);
        }
    }
    if (kind == ORI_VERT || v3_len(plane) < 1e-12f) return space_normal(normal, axes);
    return space_normal_tangent(normal, plane, axes);
}

// The edge between a and b as Blender orients it: toward the active vertex, else along its face's loop.
static void edge_pair(const Mesh* m, uint32_t a, uint32_t b, int active_kind, uint32_t active, const vec3* no,
                      vec3* normal, vec3* plane) {
    bool forward;
    if (active_kind == XF_ACTIVE_VERT && active == b) {
        uint32_t t = a;
        a = b;
        b = t;
    } else if (boundary_runs(m, a, b, &forward) && !forward) {
        uint32_t t = a;
        a = b;
        b = t;
    }
    *normal = v3_add(no[a], no[b]);
    *plane = safe_norm(v3_sub(m->co[a], m->co[b]));
}

bool xform_mesh_normal_axes(const Mesh* m, mat4 model, SelectMode mode, int active_kind, uint32_t active_index,
                            bool active_only, vec3 axes[3]) {
    (void)mode;
    identity_axes(axes);
    vec3* no = vertex_normals(m);
    if (!no) return false;
    vec3 normal = v3(0, 0, 0), plane = v3(0, 0, 0);
    int kind = ORI_NONE;
    bool active_ok = active_only &&
                     ((active_kind == XF_ACTIVE_VERT && active_index < m->vert_count && m->vsel[active_index]) ||
                      (active_kind == XF_ACTIVE_EDGE && active_index < m->edge_count && mesh_edge_selected(m, active_index)) ||
                      (active_kind == XF_ACTIVE_FACE && active_index < m->face_count && mesh_face_selected(m, active_index)));
    uint32_t faces = 0, edges = 0, verts = 0, e_one = 0, v_sel[3] = { 0, 0, 0 };
    for (uint32_t f = 0; f < m->face_count; f++)
        if (mesh_face_selected(m, f) && (!active_ok || (active_kind == XF_ACTIVE_FACE && f == active_index))) {
            normal = v3_add(normal, mesh_face_normal(m, f));
            plane = v3_add(plane, face_tangent(m, f));
            faces++;
        }
    if (!active_ok)
        for (uint32_t e = 0; e < m->edge_count; e++)
            if (mesh_edge_selected(m, e)) {
                if (!edges) e_one = e;
                edges++;
            }
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (m->vsel[v]) {
            if (verts < 3) v_sel[verts] = v;
            verts++;
        }
    if (active_ok && active_kind == XF_ACTIVE_EDGE) {
        edges = 1;
        e_one = active_index;
    } else if (active_ok && active_kind == XF_ACTIVE_VERT) {
        verts = 1;
        v_sel[0] = active_index;
    }
    if (active_ok && active_kind != XF_ACTIVE_FACE) faces = 0;
    if (faces) {
        kind = ORI_FACE;
    } else if (!active_ok && verts == 3) {
        const vec3* p[3] = { &m->co[v_sel[0]], &m->co[v_sel[1]], &m->co[v_sel[2]] };
        normal = safe_norm(v3_cross(v3_sub(*p[1], *p[0]), v3_sub(*p[2], *p[0])));
        if (v3_dot(normal, v3_add(v3_add(no[v_sel[0]], no[v_sel[1]]), no[v_sel[2]])) < 0.0f) normal = v3_scale(normal, -1.0f);
        // The most distinct edge (the other two most unlike), along the triangle (measured: Blender's tangent).
        vec3 e[3] = { v3_sub(*p[1], *p[0]), v3_sub(*p[2], *p[1]), v3_sub(*p[0], *p[2]) };
        float len[3] = { v3_len(e[0]), v3_len(e[1]), v3_len(e[2]) };
        int j = 0;
        float best = -1.0f;
        for (int k = 0; k < 3; k++) {
            float dif = fabsf(len[(k + 1) % 3] - len[(k + 2) % 3]);
            if (dif > best) {
                best = dif;
                j = k;
            }
        }
        plane = e[j];
        kind = ORI_FACE;
    } else if (edges == 1 || (!active_ok && verts == 2)) {
        uint32_t a = edges == 1 ? m->edges[e_one][0] : v_sel[0], b = edges == 1 ? m->edges[e_one][1] : v_sel[1];
        edge_pair(m, a, b, active_kind, active_index, no, &normal, &plane);
        kind = ORI_EDGE;
    } else if (verts == 1) {
        uint32_t v = v_sel[0], nb[2];
        int n = 0;
        for (uint32_t e = 0; e < m->edge_count; e++) // its two edges, along the boundary loop when there is one
            if (m->edges[e][0] == v || m->edges[e][1] == v) {
                if (n < 2) nb[n] = m->edges[e][0] == v ? m->edges[e][1] : m->edges[e][0];
                n++;
            }
        normal = no[v];
        if (n == 2) {
            bool forward;
            if (boundary_runs(m, nb[0], v, &forward) && !forward) {
                uint32_t t = nb[0];
                nb[0] = nb[1];
                nb[1] = t;
            }
            plane = v3_add(safe_norm(v3_sub(m->co[v], m->co[nb[0]])), safe_norm(v3_sub(m->co[nb[1]], m->co[v])));
        }
        kind = v3_len(plane) > 1e-12f ? ORI_EDGE : ORI_VERT;
    } else if (verts > 3) {
        for (uint32_t v = 0; v < m->vert_count; v++)
            if (m->vsel[v]) normal = v3_add(normal, no[v]);
        kind = ORI_VERT;
    }
    free(no);
    if (!orientation_to_world(kind, normal, plane, model, axes)) {
        identity_axes(axes);
        return false;
    }
    return true;
}

static int find_root(int* p, int i) {
    while (p[i] != i) i = p[i] = p[p[i]];
    return i;
}

static void unite(int* p, int a, int b) {
    a = find_root(p, a);
    b = find_root(p, b);
    if (a != b) p[a < b ? b : a] = a < b ? a : b;
}

// Individual Origins in Edit Mode (Blender's mesh islands): groups of selected faces sharing a vertex (face select
// mode) or of selected edges (vertex / edge modes). vert_elem gets each vertex's island, -1 for selected vertices on
// none (they keep their own center). Centers: the mean of the island's elements' vertices (counted per element),
// world space; axes: the Normal orientation of each island. Returns the island count, -1 without memory.
static int mesh_islands(const Mesh* m, SelectMode mode, mat4 model, int* vert_elem, vec3** centers, vec3 (**axes)[3]) {
    uint32_t nv = m->vert_count;
    int* parent = malloc(sizeof(int) * (nv ? nv : 1));
    bool* in = calloc(nv ? nv : 1, sizeof(bool));
    if (!parent || !in) {
        free(parent);
        free(in);
        return -1;
    }
    for (uint32_t v = 0; v < nv; v++) parent[v] = (int)v;
    bool faces = mode == SELECT_FACE;
    if (faces) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!mesh_face_selected(m, f)) continue;
            uint32_t s = m->face_start[f], k = m->face_size[f];
            for (uint32_t i = 0; i < k; i++) {
                in[m->loops[s + i]] = true;
                unite(parent, (int)m->loops[s], (int)m->loops[s + i]);
            }
        }
    } else {
        for (uint32_t e = 0; e < m->edge_count; e++)
            if (mesh_edge_selected(m, e)) {
                in[m->edges[e][0]] = in[m->edges[e][1]] = true;
                unite(parent, (int)m->edges[e][0], (int)m->edges[e][1]);
            }
        for (uint32_t e = 0; e < m->loose_count; e++)
            if (m->vsel[m->loose[e][0]] && m->vsel[m->loose[e][1]]) {
                in[m->loose[e][0]] = in[m->loose[e][1]] = true;
                unite(parent, (int)m->loose[e][0], (int)m->loose[e][1]);
            }
    }
    int count = 0;
    for (uint32_t v = 0; v < nv; v++) vert_elem[v] = -1;
    for (uint32_t v = 0; v < nv; v++)
        if (in[v] && find_root(parent, (int)v) == (int)v) vert_elem[v] = count++;
    for (uint32_t v = 0; v < nv; v++)
        if (in[v]) vert_elem[v] = vert_elem[find_root(parent, (int)v)];
    vec3* sum = calloc((size_t)count + 1, sizeof *sum);
    float* cnt = calloc((size_t)count + 1, sizeof *cnt);
    vec3* nsum = calloc((size_t)count + 1, sizeof *nsum);
    vec3* psum = calloc((size_t)count + 1, sizeof *psum);
    vec3(*ax)[3] = calloc((size_t)count + 1, sizeof *ax);
    vec3* no = vertex_normals(m);
    if (!sum || !cnt || !nsum || !psum || !ax || !no) {
        free(sum), free(cnt), free(nsum), free(psum), free(ax), free(no), free(parent), free(in);
        return -1;
    }
    if (faces) {
        for (uint32_t f = 0; f < m->face_count; f++) {
            if (!mesh_face_selected(m, f)) continue;
            uint32_t s = m->face_start[f], k = m->face_size[f];
            int e = vert_elem[m->loops[s]];
            for (uint32_t i = 0; i < k; i++) sum[e] = v3_add(sum[e], m->co[m->loops[s + i]]);
            cnt[e] += (float)k;
            nsum[e] = v3_add(nsum[e], mesh_face_normal(m, f));
            psum[e] = v3_add(psum[e], face_tangent(m, f));
        }
    } else {
        uint32_t total = m->edge_count + m->loose_count;
        for (uint32_t e = 0; e < total; e++) {
            const uint32_t* ev = e < m->edge_count ? m->edges[e] : m->loose[e - m->edge_count];
            if (!m->vsel[ev[0]] || !m->vsel[ev[1]]) continue;
            int k = vert_elem[ev[0]];
            sum[k] = v3_add(v3_add(sum[k], m->co[ev[0]]), m->co[ev[1]]);
            cnt[k] += 2.0f;
            nsum[k] = v3_add(v3_add(nsum[k], no[ev[0]]), no[ev[1]]);
            vec3 d = v3_sub(m->co[ev[1]], m->co[ev[0]]);
            if (v3_dot(d, psum[k]) < 0.0f) d = v3_scale(d, -1.0f); // one direction for the whole island
            psum[k] = v3_add(psum[k], d);
        }
    }
    mat4 unit = model; // the object's 3x3 with unit columns
    for (int k = 0; k < 3; k++) {
        vec3 c = safe_norm(col(model, k));
        unit.m[k * 4] = c.x, unit.m[k * 4 + 1] = c.y, unit.m[k * 4 + 2] = c.z;
    }
    for (int i = 0; i < count; i++) {
        sum[i] = mat4_mul_point(model, v3_scale(sum[i], 1.0f / fmaxf(cnt[i], 1.0f)));
        // The island's axes in object space, turned by the object's rotation without its scale (Blender's
        // island axismtx through the container's unit matrix).
        vec3 la[3];
        if (!space_normal_tangent(nsum[i], v3_scale(psum[i], -1.0f), la)) identity_axes(la); // (measured: the other way)
        for (int k = 0; k < 3; k++) ax[i][k] = safe_norm(mat4_mul_dir(unit, la[k]));
    }
    free(cnt), free(nsum), free(psum), free(no), free(parent), free(in);
    *centers = sum;
    *axes = ax;
    return count;
}

// ---------------------------------------------------------------------------
// Pivot point
// ---------------------------------------------------------------------------

typedef struct Points {
    vec3 sum, mn, mx;
    int n;
} Points;

static void add_point(Points* p, vec3 w) {
    p->sum = v3_add(p->sum, w);
    p->mn = v3(fminf(p->mn.x, w.x), fminf(p->mn.y, w.y), fminf(p->mn.z, w.z));
    p->mx = v3(fmaxf(p->mx.x, w.x), fmaxf(p->mx.y, w.y), fmaxf(p->mx.z, w.z));
    p->n++;
}

// The context of one object of a multi-object Edit Mode.
static XformCtx ctx_one(const XformCtx* c, int object) {
    XformCtx one = *c;
    one.object = object;
    one.objects = NULL;
    one.object_count = 0;
    return one;
}

static bool multi(const XformCtx* c) { return c->mode == MODE_EDIT && c->objects && c->object_count > 1; }

static void gather_one(const XformCtx* c, Points* p);

// The selection's points in world space: object origins, selected vertices, moving joints, moving bone heads (of every
// object in Edit Mode).
static bool gather_points(const XformCtx* c, Points* p) {
    p->sum = v3(0, 0, 0);
    p->mn = v3(FLT_MAX, FLT_MAX, FLT_MAX);
    p->mx = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    p->n = 0;
    if (multi(c)) {
        for (int k = 0; k < c->object_count; k++) {
            XformCtx one = ctx_one(c, c->objects[k]);
            gather_one(&one, p);
        }
    } else {
        gather_one(c, p);
    }
    return p->n > 0;
}

static void gather_one(const XformCtx* c, Points* p) {
    Scene* s = c->s;
    Mesh* m = ctx_mesh(c);
    Armature* ea = ctx_armature(c, MODE_EDIT);
    Armature* pa = ctx_armature(c, MODE_POSE);
    Curve* cu = ctx_curve(c);
    if (m) {
        mat4 model = object_matrix(ctx_object(c));
        for (uint32_t i = 0; i < m->vert_count; i++)
            if (m->vsel[i]) add_point(p, mat4_mul_point(model, m->co[i]));
    } else if (cu) { // every moving part counts, as Blender's TransData of curves
        mat4 model = object_matrix(ctx_object(c));
        for (int sp = 0; sp < cu->spline_count; sp++)
            for (int i = 0; i < cu->splines[sp].count; i++) {
                const CurvePoint* pt = &cu->splines[sp].pts[i];
                uint8_t f = curve_moving_parts(&cu->splines[sp], pt);
                if (f & CURVE_SEL_H1) add_point(p, mat4_mul_point(model, pt->h1));
                if (f & CURVE_SEL_KNOT) add_point(p, mat4_mul_point(model, pt->co));
                if (f & CURVE_SEL_H2) add_point(p, mat4_mul_point(model, pt->h2));
            }
    } else if (ea) {
        mat4 model = object_matrix(ctx_object(c));
        uint8_t stack[256];
        uint8_t* f = ea->bone_count <= 256 ? stack : malloc((size_t)ea->bone_count);
        if (!f) return;
        edit_joint_flags(ea, f);
        for (int b = 0; b < ea->bone_count; b++) {
            // A connected head counts again, as Blender's (one point per selected joint of each bone).
            if (f[b] & 1) add_point(p, mat4_mul_point(model, ea->bones[b].head));
            if (f[b] & 2) add_point(p, mat4_mul_point(model, ea->bones[b].tail));
        }
        if (f != stack) free(f);
    } else if (pa) {
        mat4 model = object_matrix(ctx_object(c));
        for (int b = 0; b < pa->bone_count; b++)
            if (pose_bone_moves(pa, b)) add_point(p, mat4_mul_point(model, bone_pose_head(&pa->bones[b])));
    } else if (c->mode == MODE_OBJECT) {
        for (int i = 0; i < s->object_count; i++)
            if (object_moves(s, i)) add_point(p, object_turn_point(&s->objects[i]));
    }
}

// The active element's center (Blender's calculateCenterActive), false without one.
static bool active_center(const XformCtx* c, vec3* out) {
    Scene* s = c->s;
    Mesh* m = ctx_mesh(c);
    Armature* ea = ctx_armature(c, MODE_EDIT);
    Armature* pa = ctx_armature(c, MODE_POSE);
    Curve* acu = ctx_curve(c);
    if (acu) {
        if (acu->active_spline < 0 || acu->active_spline >= acu->spline_count) return false;
        const CurveSpline* sp = &acu->splines[acu->active_spline];
        if (acu->active_point < 0 || acu->active_point >= sp->count || !sp->pts[acu->active_point].sel) return false;
        *out = mat4_mul_point(object_matrix(ctx_object(c)), sp->pts[acu->active_point].co);
        return true;
    }
    if (m) {
        mat4 model = object_matrix(ctx_object(c));
        vec3 p;
        uint32_t i = c->active_index;
        if (c->active_kind == XF_ACTIVE_VERT && i < m->vert_count && m->vsel[i]) p = m->co[i];
        else if (c->active_kind == XF_ACTIVE_EDGE && i < m->edge_count && mesh_edge_selected(m, i))
            p = v3_scale(v3_add(m->co[m->edges[i][0]], m->co[m->edges[i][1]]), 0.5f);
        else if (c->active_kind == XF_ACTIVE_FACE && i < m->face_count && mesh_face_selected(m, i)) p = mesh_face_center(m, i);
        else return false;
        *out = mat4_mul_point(model, p);
        return true;
    }
    if (ea || pa) {
        Armature* a = ea ? ea : pa;
        if (a->active < 0 || a->active >= a->bone_count || !armature_bone_visible(a, a->active)) return false;
        const Bone* b = &a->bones[a->active];
        mat4 model = object_matrix(ctx_object(c));
        if (pa) {
            if (!b->select) return false;
            *out = mat4_mul_point(model, bone_pose_head(b));
            return true;
        }
        if (!b->select && !b->select_head && !b->select_tail) return false;
        bool tail_only = b->select_tail && !b->select_head && !b->select;
        *out = mat4_mul_point(model, tail_only ? b->tail : b->head);
        return true;
    }
    if (c->mode == MODE_OBJECT && s->active >= 0 && s->active < s->object_count && s->objects[s->active].selected) {
        *out = object_turn_point(&s->objects[s->active]);
        return true;
    }
    return false;
}

bool xform_center(const XformCtx* c, int pivot, vec3* out) {
    Points p;
    if (!gather_points(c, &p)) return false;
    if (pivot == PIVOT_CURSOR) *out = c->s->cursor;
    else if (pivot == PIVOT_CLICK && c->click_ok) *out = c->click_co;
    else if (pivot == PIVOT_BOUNDS) *out = v3_scale(v3_add(p.mn, p.mx), 0.5f);
    else if (pivot != PIVOT_ACTIVE || !active_center(c, out)) *out = v3_scale(p.sum, 1.0f / (float)p.n); // median
    return true;
}

// ---------------------------------------------------------------------------
// Orientations
// ---------------------------------------------------------------------------

// The object Local / Normal follow in Object Mode: the active one if selected, else the first selected.
static int reference_object(const XformCtx* c) {
    Scene* s = c->s;
    if (c->mode != MODE_OBJECT) return ctx_object(c) ? c->object : -1;
    if (s->active >= 0 && s->active < s->object_count && s->objects[s->active].selected) return s->active;
    for (int i = 0; i < s->object_count; i++)
        if (s->objects[i].selected) return i;
    return -1;
}

// Bones' Normal orientation (Blender's): the summed Z (normal) and Y (direction) axes of the selected / moving bones.
static bool bones_normal_axes(const XformCtx* c, const Armature* a, bool pose, vec3 axes[3]) {
    mat4 model = object_matrix(ctx_object(c));
    vec3 normal = v3(0, 0, 0), plane = v3(0, 0, 0);
    bool any = false;
    for (int b = 0; b < a->bone_count; b++) {
        const Bone* bone = &a->bones[b];
        if (pose ? !pose_bone_moves(a, b) : (!armature_bone_visible(a, b) || !bone->select)) continue;
        mat4 m = pose ? bone->pose : bone_rest_matrix(bone->head, bone->tail, bone->roll);
        normal = v3_add(normal, safe_norm(col(m, 2)));
        plane = v3_add(plane, safe_norm(col(m, 1)));
        any = true;
    }
    if (!any) return false;
    if (pose) { // both by the inverse transpose, Z kept exact
        mat4 inv;
        if (!mat4_inverse(model, &inv)) return false;
        normal = inverse_transpose(inv, normal);
        plane = inverse_transpose(inv, plane);
        return space_normal_tangent(normal, plane, axes);
    }
    return orientation_to_world(ORI_EDGE, normal, plane, model, axes);
}

void xform_axes(const XformCtx* c, int orientation, vec3 axes[3]) {
    Scene* s = c->s;
    identity_axes(axes);
    Object* eo = c->mode != MODE_OBJECT ? ctx_object(c) : NULL;
    Armature* pa = ctx_armature(c, MODE_POSE);
    Armature* ea = ctx_armature(c, MODE_EDIT);
    Mesh* m = ctx_mesh(c);
    switch (orientation) {
    case ORIENT_GLOBAL: return;
    case ORIENT_VIEW:
        if (c->view) {
            axes[0] = c->view->right;
            axes[1] = c->view->up;
            axes[2] = v3_scale(c->view->forward, -1.0f);
        }
        return;
    case ORIENT_CURSOR: matrix_axes(mat4_euler_xyz(s->cursor_rot), axes); return;
    case ORIENT_PARENT:
        if (pa && pa->active >= 0 && pa->active < pa->bone_count) {
            int p = pa->bones[pa->active].parent;
            if (p >= 0 && p < pa->bone_count) matrix_axes(mat4_mul(object_matrix(eo), pa->bones[p].pose), axes);
            return;
        }
        {
            int o = reference_object(c);
            if (o >= 0 && s->objects[o].parent >= 0 && s->objects[o].parent < s->object_count)
                matrix_axes(object_matrix(&s->objects[s->objects[o].parent]), axes);
        }
        return;
    case ORIENT_NORMAL:
        if (m) {
            xform_mesh_normal_axes(m, object_matrix(eo), c->select_mode, c->active_kind, c->active_index,
                                   s->pivot_point == PIVOT_ACTIVE, axes);
            return;
        }
        if (ea || pa) {
            if (!bones_normal_axes(c, ea ? ea : pa, pa != NULL, axes)) identity_axes(axes);
            return;
        }
        {
            int o = reference_object(c);
            if (o < 0) return;
            mat4 w = object_matrix(&s->objects[o]);
            if (!space_normal_tangent(col(w, 2), col(w, 1), axes)) identity_axes(axes);
        }
        return;
    case ORIENT_GIMBAL:
        if (pa) { // quaternion bones have no gimbal: Blender falls to Normal
            if (!bones_normal_axes(c, pa, true, axes)) identity_axes(axes);
            return;
        }
        {
            int o = reference_object(c);
            if (o >= 0) object_gimbal(s, &s->objects[o], axes);
        }
        return;
    case ORIENT_LOCAL:
    default:
        // Bones: the active bone's axes in Pose Mode; the object's in Edit Mode.
        if (pa && pa->active >= 0 && pa->active < pa->bone_count) {
            matrix_axes(mat4_mul(object_matrix(eo), pa->bones[pa->active].pose), axes);
            return;
        }
        {
            int o = reference_object(c);
            if (o >= 0) matrix_axes(object_matrix(&s->objects[o]), axes);
        }
        return;
    }
}

void xform_orientation_slots(const XformCtx* c, int types[2], vec3 axes[2][3]) {
    int o = c->s->orientation >= 0 && c->s->orientation < ORIENT_COUNT ? c->s->orientation : ORIENT_GLOBAL;
    types[0] = o;
    types[1] = o == ORIENT_GLOBAL ? ORIENT_LOCAL : ORIENT_GLOBAL;
    for (int k = 0; k < 2; k++) xform_axes(c, types[k], axes[k]);
    if (c->s->pivot_point == PIVOT_CLICK && c->click_ok) { // the clicked point's axes come first (Modo's action axis)
        types[0] = ORIENT_NORMAL;
        for (int i = 0; i < 3; i++) axes[0][i] = c->click_axes[i];
    }
}

// ---------------------------------------------------------------------------
// The transform
// ---------------------------------------------------------------------------

static bool grow(void** p, size_t elem, int n) {
    void* q = realloc(*p, elem * (size_t)(n > 0 ? n : 1));
    if (!q) return false;
    *p = q;
    return true;
}

static bool reserve_elems(Xform* x, int n) {
    if (n <= x->elem_cap) return true;
    if (!grow((void**)&x->elem_center, sizeof *x->elem_center, n) || !grow((void**)&x->elem_local, sizeof *x->elem_local, n) ||
        !grow((void**)&x->elem_gimbal, sizeof *x->elem_gimbal, n) || !grow((void**)&x->elem_normal, sizeof *x->elem_normal, n))
        return false;
    x->elem_cap = n;
    return true;
}

// ---------------------------------------------------------------------------
// Affect Transform (Blender's constraintTransLim / RotLim / SizeLim): the limits that have it stop what the transform
// writes, so a channel never goes past its limit and moving back answers at once (22/11/2026)
// ---------------------------------------------------------------------------

static vec3 compat_euler(mat4 m, vec3 old);

// A bone's channels through its Local Space limits with Affect Transform.
static bool bone_limited(const Bone* b, vec3* loc, float q[4], vec3* scale) {
    int order = b->rot_order ? b->rot_order : ROT_ORDER_XYZ;
    bool changed = false;
    for (int k = 0; k < b->con_count; k++)
        if (b->cons[k].owner_space == CON_SPACE_LOCAL) changed |= limit_transform_channels(&b->cons[k], loc, q, scale, order);
    return changed;
}

// An object's channels (rotation: Euler XYZ) through its limits with Affect Transform: Local Space, or World Space
// for an object without a parent (the same space; under a parent Blender's world limits are left to the evaluation).
static bool object_limited(const Scene* s, int obj, vec3* loc, vec3* rot, vec3* scale) {
    const RigData* r = &s->rig;
    bool root = s->objects[obj].parent < 0, changed = false;
    for (int k = 0; k < r->ocon_count; k++) {
        const BoneConstraint* c = &r->ocons[k].c;
        if (r->ocons[k].object != obj || !limit_transform_takes(c)) continue;
        if (c->owner_space != CON_SPACE_LOCAL && !(root && c->owner_space == CON_SPACE_WORLD)) continue;
        float q[4];
        quat_from_mat4(mat4_euler_xyz(*rot), q);
        if (!limit_transform_channels(c, loc, q, scale, ROT_ORDER_XYZ)) continue;
        if (c->type == CON_LIMIT_ROTATION) *rot = compat_euler(mat4_from_quat(q), *rot);
        changed = true;
    }
    return changed;
}

static bool save_bones(Xform* x, const Armature* a) {
    int n = a->bone_count;
    if (n > x->bone_cap) {
        int cap = n * 2;
        if (!grow((void**)&x->bone_loc, sizeof *x->bone_loc, cap) || !grow((void**)&x->bone_scale, sizeof *x->bone_scale, cap) ||
            !grow((void**)&x->head, sizeof *x->head, cap) || !grow((void**)&x->tail, sizeof *x->tail, cap) ||
            !grow((void**)&x->bone_quat, sizeof *x->bone_quat, cap) || !grow((void**)&x->roll, sizeof *x->roll, cap) ||
            !grow((void**)&x->pose, sizeof *x->pose, cap) || !grow((void**)&x->pose_unfix, sizeof *x->pose_unfix, cap) ||
            !grow((void**)&x->joint, sizeof *x->joint, cap) ||
            !grow((void**)&x->moves, sizeof *x->moves, cap))
            return false;
        x->bone_cap = cap;
    }
    for (int b = 0; b < n; b++) {
        const Bone* bone = &a->bones[b];
        x->bone_loc[b] = bone->loc;
        x->bone_scale[b] = bone->scale;
        memcpy(x->bone_quat[b], bone->quat, sizeof bone->quat);
        x->head[b] = bone->head;
        x->tail[b] = bone->tail;
        x->roll[b] = bone->roll;
        x->pose[b] = bone->pose;
        // the constraints' share of the pose shown: shown x inverse(the pose of the channels), its inverse kept
        // (a channel already past an Affect Transform limit, from an older file, counts at the limit: else its
        // overshoot would stay in the fix and the first move back would do nothing until it was undone)
        vec3 lloc = bone->loc, lscale = bone->scale;
        float lq[4];
        memcpy(lq, bone->quat, sizeof lq);
        bone_limited(bone, &lloc, lq, &lscale);
        mat4 chan = mat4_mul(mat4_translate(lloc), mat4_mul(mat4_from_quat(lq), mat4_scale(lscale)));
        mat4 own = armature_local_to_pose(a, b, chan), own_inv, fix_inv = mat4_identity();
        if (mat4_inverse(own, &own_inv)) {
            mat4 fix = mat4_mul(bone->pose, own_inv);
            float d = 0.0f;
            for (int k = 0; k < 16; k++) {
                float e = fabsf(fix.m[k] - ((k % 5) == 0 ? 1.0f : 0.0f));
                d = e > d ? e : d;
            }
            if (d > 1e-5f && !mat4_inverse(fix, &fix_inv)) fix_inv = mat4_identity();
        }
        x->pose_unfix[b] = fix_inv;
    }
    edit_joint_flags(a, x->joint);
    return true;
}

// One object's part of a transform (center: the common pivot already found, NULL: found here).
static bool begin_one(Xform* x, const XformCtx* c, ModalMode mode, const vec3* center) {
    Scene* s = c->s;
    x->kind = XK_NONE;
    x->object = c->object;
    x->mode = mode;
    x->pivot = s->pivot_point >= 0 && s->pivot_point < PIVOT_COUNT ? s->pivot_point : PIVOT_MEDIAN;
    x->only_loc = s->pivot_only_loc;
    x->has_normal = false;
    if (center) x->center = *center;
    else if (!xform_center(c, x->pivot, &x->center)) return false;
    bool individual = x->pivot == PIVOT_INDIVIDUAL;
    Mesh* m = ctx_mesh(c);
    Armature* ea = ctx_armature(c, MODE_EDIT);
    Armature* pa = ctx_armature(c, MODE_POSE);
    Curve* cu = ctx_curve(c);
    if (cu) { // every point saved; Individual Origins: each knot is its own center
        int n = curve_point_count(cu);
        if (n > x->cpt_cap) {
            if (!grow((void**)&x->cpts, sizeof *x->cpts, n)) return false;
            x->cpt_cap = n;
        }
        if (!reserve_elems(x, n > 0 ? n : 1)) return false;
        mat4 model = object_matrix(ctx_object(c));
        int k = 0;
        for (int sp = 0; sp < cu->spline_count; sp++)
            for (int i = 0; i < cu->splines[sp].count; i++, k++) {
                x->cpts[k] = cu->splines[sp].pts[i];
                x->elem_center[k] = individual ? mat4_mul_point(model, x->cpts[k].co) : x->center;
            }
        x->cpt_count = n;
        x->elem_count = n;
        x->kind = XK_CURVE;
        return true;
    }
    if (m) {
        uint32_t n = m->vert_count;
        if (n > x->co_cap) {
            if (!grow((void**)&x->co, sizeof *x->co, (int)n) || !grow((void**)&x->vert_elem, sizeof *x->vert_elem, (int)n))
                return false;
            x->co_cap = n;
        }
        memcpy(x->co, m->co, sizeof *m->co * n);
        x->co_count = n;
        uint32_t sel = 0;
        for (uint32_t v = 0; v < n; v++) sel += m->vsel[v] ? 1 : 0;
        if (sel > x->moved_cap) {
            if (!grow((void**)&x->moved, sizeof *x->moved, (int)sel)) return false;
            x->moved_cap = sel;
        }
        x->moved_count = 0;
        for (uint32_t v = 0; v < n; v++)
            if (m->vsel[v]) x->moved[x->moved_count++] = v;
        free(x->fw);
        x->fw = NULL;
        if (c->falloff && c->falloff->type != FALLOFF_NONE && mode != MODAL_NONE) {
            // the falloff: every vertex it reaches moves, by its weight
            x->fw = malloc(sizeof *x->fw * (n ? n : 1));
            if (x->fw) {
                uint32_t reach = xform_falloff_weights(c->falloff, m, object_matrix(ctx_object(c)), x->fw);
                if (reach > x->moved_cap) {
                    if (!grow((void**)&x->moved, sizeof *x->moved, (int)reach)) return false;
                    x->moved_cap = reach;
                }
                x->moved_count = 0;
                for (uint32_t v = 0; v < n; v++)
                    if (x->fw[v] > 0.0f) x->moved[x->moved_count++] = v;
            }
        }
        if (individual) {
            vec3* centers = NULL;
            vec3(*axes)[3] = NULL;
            int count = mesh_islands(m, c->select_mode, object_matrix(ctx_object(c)), x->vert_elem, &centers, &axes);
            if (count < 0 || !reserve_elems(x, count)) {
                free(centers);
                free(axes);
                return false;
            }
            memcpy(x->elem_center, centers, sizeof *centers * (size_t)count);
            memcpy(x->elem_normal, axes, sizeof *axes * (size_t)count);
            free(centers);
            free(axes);
            x->elem_count = count;
            x->has_normal = true;
        } else {
            if (!reserve_elems(x, 1)) return false;
            x->elem_center[0] = x->center;
            x->elem_count = 1;
            for (uint32_t v = 0; v < n; v++) x->vert_elem[v] = 0;
        }
        x->kind = XK_MESH;
    } else if (ea || pa) {
        Armature* a = ea ? ea : pa;
        if (!save_bones(x, a) || !reserve_elems(x, a->bone_count)) return false;
        mat4 model = object_matrix(ctx_object(c));
        for (int b = 0; b < a->bone_count; b++) {
            const Bone* bone = &a->bones[b];
            x->elem_center[b] = individual ? mat4_mul_point(model, pa ? bone_pose_head(bone) : bone->head) : x->center;
            mat4 w = mat4_mul(model, pa ? bone->pose : bone_rest_matrix(bone->head, bone->tail, bone->roll));
            matrix_axes(w, x->elem_local[b]);
            memcpy(x->elem_gimbal[b], x->elem_local[b], sizeof x->elem_local[b]); // quaternions: Local
            memcpy(x->elem_normal[b], x->elem_local[b], sizeof x->elem_local[b]);
        }
        x->elem_count = a->bone_count;
        x->has_normal = ea && individual;
        if (pa) {
            for (int b = 0; b < a->bone_count; b++) x->moves[b] = pose_bone_moves(a, b) ? 1 : 0;
            // Rotating about Individual Origins also turns the selected children (Blender's BONE_TRANSFORM_CHILD).
            if (individual && mode == MODAL_ROTATE)
                for (int b = 0; b < a->bone_count; b++)
                    if (!x->moves[b] && pose_selected(a, b)) x->moves[b] = 2;
        }
        x->kind = ea ? XK_EDIT_BONES : XK_POSE;
    } else if (c->mode == MODE_OBJECT) {
        int n = s->object_count;
        if (n > x->obj_cap) {
            if (!grow((void**)&x->loc, sizeof *x->loc, n) || !grow((void**)&x->rot, sizeof *x->rot, n) ||
                !grow((void**)&x->scale, sizeof *x->scale, n) || !grow((void**)&x->parent, sizeof *x->parent, n) ||
                !grow((void**)&x->skip, sizeof *x->skip, n))
                return false;
            x->obj_cap = n;
        }
        if (!reserve_elems(x, n)) return false;
        for (int i = 0; i < n; i++) {
            Object* o = &s->objects[i];
            x->loc[i] = o->loc;
            x->rot[i] = o->rot;
            x->scale[i] = o->scale;
            x->parent[i] = o->parent_mat;
            vec3 lloc = o->loc, lrot = o->rot, lscale = o->scale;
            if (object_limited(s, i, &lloc, &lrot, &lscale)) {
                // past an Affect Transform limit (an older file): the constraints' share measured at the limit, so
                // the move starts from what is seen (parent_mat holds the object constraints' effect)
                mat4 w = object_matrix(o), linv;
                o->loc = lloc, o->rot = lrot, o->scale = lscale;
                if (mat4_inverse(object_local_matrix(o), &linv)) x->parent[i] = mat4_mul(w, linv);
                o->loc = x->loc[i], o->rot = x->rot[i], o->scale = x->scale[i];
            }
            x->skip[i] = !object_moves(s, i);
            x->elem_center[i] = individual ? object_world_pos(o) : x->center;
            // MI31: an object with pivots turns about its rotate pivot and scales about its scale pivot when it is
            // its own center (Individual Origins, or alone under a pivot point other than the 3D cursor)
            if (object_has_pivots(o) && (individual || (x->pivot != PIVOT_CURSOR && moving_objects(s) == 1)))
                x->elem_center[i] = object_pivot_world(o, mode == MODAL_SCALE ? OBJ_PIVOT_SCALE : OBJ_PIVOT_ROTATE);
            matrix_axes(object_matrix(o), x->elem_local[i]);
            object_gimbal(s, o, x->elem_gimbal[i]);
        }
        x->elem_count = n;
        x->kind = XK_OBJECTS;
    }
    return x->kind != XK_NONE;
}

static void free_subs(Xform* x) {
    for (int k = 0; k < x->sub_count; k++) xform_free(&x->sub[k]);
    free(x->sub);
    x->sub = NULL;
    x->sub_count = 0;
}

bool xform_begin(Xform* x, const XformCtx* c, ModalMode mode) {
    free_subs(x);
    if (!multi(c)) return begin_one(x, c, mode, NULL);
    // Multi-object Edit Mode: one pivot for every object's selection, the active object here and the others in sub
    Scene* s = c->s;
    int pivot = s->pivot_point >= 0 && s->pivot_point < PIVOT_COUNT ? s->pivot_point : PIVOT_MEDIAN;
    vec3 center;
    if (!xform_center(c, pivot, &center)) return false;
    if (!begin_one(x, c, mode, &center)) return false;
    x->sub = calloc((size_t)c->object_count, sizeof *x->sub);
    if (!x->sub) return true;
    for (int k = 0; k < c->object_count; k++) {
        if (c->objects[k] == c->object) continue;
        XformCtx one = ctx_one(c, c->objects[k]);
        Xform* sx = &x->sub[x->sub_count];
        if (begin_one(sx, &one, mode, &center)) x->sub_count++;
        else xform_free(sx);
    }
    return true;
}

static void restore_bones(Xform* x, Armature* a, bool edit) {
    for (int b = 0; b < a->bone_count && b < x->bone_cap; b++) {
        Bone* bone = &a->bones[b];
        bone->loc = x->bone_loc[b];
        bone->scale = x->bone_scale[b];
        memcpy(bone->quat, x->bone_quat[b], sizeof bone->quat);
        if (edit) {
            bone->head = x->head[b];
            bone->tail = x->tail[b];
            bone->roll = x->roll[b];
        }
    }
    if (edit) a->revision++;
    armature_update(a);
}

// Blender's ElementResize for objects and pose bones: the new scale factors are the lengths of the element's axes
// after the scale matrix (TransMat3ToSize), negative where an axis flips.
static vec3 size_factors(mat4 lin, const vec3 axes[3]) {
    vec3 f;
    for (int i = 0; i < 3; i++) {
        vec3 t = mat4_mul_dir(lin, axes[i]);
        float l = v3_len(t);
        v3_set(&f, i, v3_dot(t, axes[i]) < 0.0f ? -l : l);
    }
    return f;
}

// Blender's mat3_to_compatible_eulO (XYZ): the Euler of the matrix with normalized columns, of its two solutions the
// one closest to old.
static vec3 compat_euler(mat4 m, vec3 old) {
    for (int k = 0; k < 3; k++) {
        vec3 c = safe_norm(col(m, k));
        m.m[k * 4] = c.x, m.m[k * 4 + 1] = c.y, m.m[k * 4 + 2] = c.z;
    }
    float cy = hypotf(m.m[0], m.m[1]);
    vec3 e[2];
    if (cy > 16.0f * FLT_EPSILON) {
        e[0] = v3(atan2f(m.m[6], m.m[10]), atan2f(-m.m[2], cy), atan2f(m.m[1], m.m[0]));
        e[1] = v3(atan2f(-m.m[6], -m.m[10]), atan2f(-m.m[2], -cy), atan2f(-m.m[1], -m.m[0]));
    } else {
        e[0] = e[1] = v3(atan2f(-m.m[9], m.m[5]), atan2f(-m.m[2], cy), 0.0f);
    }
    float best = 1e30f;
    vec3 out = e[0];
    for (int s = 0; s < 2; s++) {
        float d = 0.0f;
        for (int i = 0; i < 3; i++) {
            float a = v3_get(e[s], i), o = v3_get(old, i);
            a += 2.0f * TL_PI * roundf((o - a) / (2.0f * TL_PI));
            v3_set(&e[s], i, a);
            d += fabsf(a - o);
        }
        if (d < best) {
            best = d;
            out = e[s];
        }
    }
    return out;
}

static vec3 xf_point(vec3 c, mat4 lin, vec3 d, vec3 p) { return v3_add(v3_add(c, mat4_mul_dir(lin, v3_sub(p, c))), d); }

static void apply_objects(Xform* x, const XformCtx* c, const View3D* v) {
    Scene* s = c->s;
    int orient = view3d_modal_orientation(v), moving = 0;
    for (int i = 0; i < s->object_count && i < x->obj_cap; i++)
        if (!x->skip[i]) moving++;
    for (int i = 0; i < s->object_count && i < x->obj_cap; i++) {
        if (x->skip[i]) continue;
        Object* o = &s->objects[i];
        // Local and Gimbal: each object along its own axes (Blender's setLocalConstraint with several objects).
        const vec3* axes = NULL;
        if (moving > 1 && orient == ORIENT_LOCAL) axes = x->elem_local[i];
        else if (moving > 1 && orient == ORIENT_GIMBAL) axes = x->elem_gimbal[i];
        mat4 lin, pinv;
        vec3 d;
        view3d_modal_xf(v, axes, &lin, &d);
        mat4 pm = x->parent[i];
        if (!mat4_inverse(pm, &pinv)) continue;
        bool pivots = object_has_pivots(o);
        // MI31: with pivots, the pivot of the operation is the point that goes through the transform (the origin
        // follows it); without them it is the origin, as always
        int which = v->modal == MODAL_SCALE && !x->only_loc ? OBJ_PIVOT_SCALE : OBJ_PIVOT_ROTATE;
        vec3 anchor = v3(0, 0, 0);
        if (pivots) {
            o->loc = x->loc[i], o->rot = x->rot[i], o->scale = x->scale[i];
            anchor = mat4_mul_point(pinv, xf_point(x->elem_center[i], lin, d, mat4_mul_point(pm, object_pivot_local(o, which))));
        } else {
            o->loc = mat4_mul_point(pinv, xf_point(x->elem_center[i], lin, d, mat4_mul_point(pm, x->loc[i])));
        }
        o->rot = x->rot[i];
        o->scale = x->scale[i];
        if (x->only_loc) {
            if (pivots) o->loc = v3_add(o->loc, v3_sub(anchor, object_pivot_local(o, which)));
            object_limited(s, i, &o->loc, &o->rot, &o->scale);
            continue;
        }
        if (v->modal == MODAL_ROTATE) {
            // Through the parent's 3x3 with its scale (Blender's td->mtx / smtx), then the Euler of the normalized
            // result: under a non-uniformly scaled parent the rotation shears (measured).
            mat4 p3 = pm, p3i;
            p3.m[12] = p3.m[13] = p3.m[14] = 0.0f;
            if (!mat4_inverse(p3, &p3i)) p3i = mat4_identity();
            mat4 r = mat4_mul(p3i, mat4_mul(lin, mat4_mul(p3, mat4_euler_xyz(x->rot[i]))));
            o->rot = compat_euler(r, x->rot[i]);
        } else if (v->modal == MODAL_SCALE) {
            o->scale = v3_mul(x->scale[i], size_factors(lin, x->elem_local[i]));
        }
        if (pivots) o->loc = v3_add(o->loc, v3_sub(anchor, object_pivot_local(o, which))); // the pivot lands on anchor
        object_limited(s, i, &o->loc, &o->rot, &o->scale);
    }
    scene_update_world(s);
}

typedef struct MeshApplyJob {
    Xform* x;
    Mesh* m;
    const View3D* v;
    mat4 model, inv, lin0;
    vec3 d0;
    bool own_axes;
    bool turn;        // a rotation about one axis: the falloff scales its angle (Twist)
    vec3 turn_axis;
    float turn_angle;
} MeshApplyJob;

// The rotation part of lin as an axis and an angle (0..pi), false for none.
static bool rot_axis_angle(mat4 r, vec3* axis, float* angle) {
    float tr = r.m[0] + r.m[5] + r.m[10];
    float c = clampf((tr - 1.0f) * 0.5f, -1.0f, 1.0f);
    *angle = acosf(c);
    vec3 a = v3(r.m[6] - r.m[9], r.m[8] - r.m[2], r.m[1] - r.m[4]);
    float l = v3_len(a);
    if (*angle < 1e-7f) return false;
    if (l < 1e-6f) { // about pi: the axis from the largest diagonal
        int i = r.m[0] >= r.m[5] && r.m[0] >= r.m[10] ? 0 : (r.m[5] >= r.m[10] ? 1 : 2);
        vec3 col_i = v3(r.m[i * 4], r.m[i * 4 + 1], r.m[i * 4 + 2]);
        v3_set(&col_i, i, v3_get(col_i, i) + 1.0f);
        a = col_i;
        l = v3_len(a);
        if (l < 1e-6f) return false;
    }
    *axis = v3_scale(a, 1.0f / l);
    return true;
}

// The vertex at w moved by the transform (center, lin, d) only by weight wt: the move and the scale in part, the
// rotation by part of its angle.
static vec3 falloff_point(const MeshApplyJob* j, vec3 center, mat4 lin, vec3 d, vec3 w, float wt) {
    if (wt >= 1.0f) return xf_point(center, lin, d, w);
    if (j->v->modal == MODAL_ROTATE) {
        vec3 axis;
        float ang;
        if (j->turn) {
            axis = j->turn_axis;
            ang = j->turn_angle;
        } else if (!rot_axis_angle(lin, &axis, &ang)) {
            return v3_add(w, v3_scale(d, wt));
        }
        return xf_point(center, mat4_rot_axis(axis, ang * wt), v3_scale(d, wt), w);
    }
    vec3 full = xf_point(center, lin, d, w);
    return v3_add(w, v3_scale(v3_sub(full, w), wt));
}

#define APPLY_CHUNK 8192

static void apply_mesh_chunk(void* arg, int c) {
    MeshApplyJob* j = arg;
    Xform* x = j->x;
    uint32_t k0 = (uint32_t)c * APPLY_CHUNK, k1 = k0 + APPLY_CHUNK < x->moved_count ? k0 + APPLY_CHUNK : x->moved_count;
    for (uint32_t k = k0; k < k1; k++) {
        uint32_t i = x->moved[k];
        vec3 w = mat4_mul_point(j->model, x->co[i]);
        int e = x->vert_elem[i];
        mat4 lin = j->lin0;
        vec3 d = j->d0;
        if (j->own_axes && e >= 0) view3d_modal_xf(j->v, x->elem_normal[e], &lin, &d);
        vec3 center = e >= 0 && e < x->elem_count ? x->elem_center[e] : w; // a lone vertex: its own center
        if (x->fw) {
            if (e < 0 && !j->m->vsel[i]) center = x->center; // reached by the falloff: about the pivot
            j->m->co[i] = mat4_mul_point(j->inv, falloff_point(j, center, lin, d, w, x->fw[i]));
            continue;
        }
        j->m->co[i] = mat4_mul_point(j->inv, xf_point(center, lin, d, w));
    }
}

// Only the selected vertices are written (the others keep their positions) and only what they touch is updated.
static void apply_mesh(Xform* x, const XformCtx* c, const View3D* v) {
    Mesh* m = ctx_mesh(c);
    if (!m || x->co_count != m->vert_count) return;
    MeshApplyJob j = { x, m, v };
    j.model = object_matrix(ctx_object(c));
    if (!mat4_inverse(j.model, &j.inv)) return;
    bool individual = x->pivot == PIVOT_INDIVIDUAL;
    // Normal with Individual Origins: each island along its own normal (Blender's checkUseAxisMatrix).
    j.own_axes = individual && x->has_normal && view3d_modal_orientation(v) == ORIENT_NORMAL;
    view3d_modal_xf(v, NULL, &j.lin0, &j.d0);
    if (v->modal == MODAL_ROTATE && v3_dot(v->xf_turn_axis, v->xf_turn_axis) > 0.5f && !j.own_axes) {
        j.turn = true;
        j.turn_axis = v->xf_turn_axis;
        j.turn_angle = v->xf_turn_angle;
    }
    int chunks = (int)((x->moved_count + APPLY_CHUNK - 1) / APPLY_CHUNK);
    if (chunks > 1) tl_parallel_for(chunks, apply_mesh_chunk, &j);
    else if (chunks) apply_mesh_chunk(&j, 0);
    mesh_update_positions_verts(m, x->moved, x->moved_count);
}

static void apply_edit_bones(Xform* x, const XformCtx* c, const View3D* v) {
    Armature* a = ctx_armature(c, MODE_EDIT);
    if (!a || a->bone_count > x->bone_cap) return;
    mat4 obj = object_matrix(ctx_object(c)), inv;
    if (!mat4_inverse(obj, &inv)) return;
    bool individual = x->pivot == PIVOT_INDIVIDUAL;
    bool own_axes = individual && view3d_modal_orientation(v) == ORIENT_NORMAL;
    const uint8_t* f = x->joint;
    for (int b = 0; b < a->bone_count; b++) {
        Bone* bone = &a->bones[b];
        mat4 lin;
        vec3 d;
        view3d_modal_xf(v, own_axes ? x->elem_normal[b] : NULL, &lin, &d);
        vec3 h = mat4_mul_point(obj, x->head[b]), t = mat4_mul_point(obj, x->tail[b]);
        // Individual Origins: a head about itself, a tail about its bone's head (Blender's).
        vec3 ch = individual ? h : x->center, ct = individual ? h : x->center;
        bone->head = (f[b] & 1) ? mat4_mul_point(inv, xf_point(ch, lin, d, h)) : x->head[b];
        bone->tail = (f[b] & 2) ? mat4_mul_point(inv, xf_point(ct, lin, d, t)) : x->tail[b];
        bone->roll = x->roll[b];
    }
    for (int b = 0; b < a->bone_count; b++) // a connected head is its parent's tail
        if (connected_head(a, b) && (f[b] & 1)) a->bones[b].head = a->bones[a->bones[b].parent].tail;
    for (int b = 0; b < a->bone_count; b++) {
        if (!f[b]) continue;
        // The roll keeps Z where the shortest turn from the old Y to the new one takes it (Blender's
        // recalcData_edit_armature: rotation_between_vecs_to_quat on the bone's axes).
        Bone* bone = &a->bones[b];
        mat4 r0 = bone_rest_matrix(x->head[b], x->tail[b], x->roll[b]);
        vec3 y0 = safe_norm(col(r0, 1)), y1 = safe_norm(v3_sub(bone->tail, bone->head)), z = col(r0, 2);
        vec3 axis = v3_cross(y0, y1);
        float sn = v3_len(axis), cs = v3_dot(y0, y1);
        if (sn > 1e-7f) {
            z = mat4_mul_dir(mat4_rot_axis(v3_scale(axis, 1.0f / sn), atan2f(sn, cs)), z);
        } else if (cs < 0.0f) { // turned around: half a turn about an axis across Y
            vec3 o = v3_cross(y0, fabsf(y0.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0));
            z = mat4_mul_dir(mat4_rot_axis(safe_norm(o), TL_PI), z);
        }
        bone->roll = bone_roll_from_z(bone->head, bone->tail, z);
    }
    a->revision++;
    armature_update(a);
}

static void apply_pose(Xform* x, const XformCtx* c, const View3D* v) {
    Armature* a = ctx_armature(c, MODE_POSE);
    if (!a || a->bone_count > x->bone_cap) return;
    mat4 obj = object_matrix(ctx_object(c)), inv;
    if (!mat4_inverse(obj, &inv)) return;
    restore_bones(x, a, false); // every bone back at the start: the bases below are the unmoved parents
    int orient = view3d_modal_orientation(v), moving = 0;
    for (int b = 0; b < a->bone_count; b++)
        if (x->moves[b]) moving++;
    bool individual = x->pivot == PIVOT_INDIVIDUAL;
    for (int b = 0; b < a->bone_count; b++) {
        if (!x->moves[b]) continue;
        Bone* bone = &a->bones[b];
        const vec3* axes = moving > 1 && (orient == ORIENT_LOCAL || orient == ORIENT_GIMBAL) ? x->elem_local[b] : NULL;
        mat4 lin;
        vec3 d;
        view3d_modal_xf(v, axes, &lin, &d);
        // A child turned with its parent starts from where the parent took it.
        mat4 w = mat4_mul(obj, x->moves[b] == 2 ? bone->pose : x->pose[b]);
        vec3 head = col(w, 3);
        vec3 center = individual ? head : x->center;
        if (v->modal == MODAL_SCALE) {
            // Measured in Blender 5.1: a pose bone's head scales in the armature's space by the world scale matrix
            // (its ElementResize applies the world matrix to the armature space offset). The same for uniform
            // scales; along an axis the head moves along that axis turned once more by the armature object.
            vec3 hl = mat4_mul_point(inv, head), cl = mat4_mul_point(inv, center);
            head = mat4_mul_point(obj, xf_point(cl, lin, mat4_mul_dir(inv, d), hl));
        } else {
            head = xf_point(center, lin, d, head);
        }
        bool turn = v->modal == MODAL_ROTATE && !x->only_loc;
        if (turn) w = mat4_mul(lin, w);
        w.m[12] = head.x;
        w.m[13] = head.y;
        w.m[14] = head.z;
        armature_set_pose_matrix(a, b, mat4_mul(x->pose_unfix[b], mat4_mul(inv, w))); // through its constraints (#178)
        if (!turn) memcpy(bone->quat, x->bone_quat[b], sizeof bone->quat);
        bone->scale = v->modal == MODAL_SCALE && !x->only_loc ? v3_mul(x->bone_scale[b], size_factors(lin, x->elem_local[b]))
                                                              : x->bone_scale[b];
        // Transform locks: the locked axes of the channels keep their start values (rotation as Euler XYZ).
        for (int k = 0; k < 3; k++) {
            if (bone->lock_loc[k]) v3_set(&bone->loc, k, v3_get(x->bone_loc[b], k));
            if (bone->lock_scale[k]) v3_set(&bone->scale, k, v3_get(x->bone_scale[b], k));
        }
        if (bone->lock_rot[0] || bone->lock_rot[1] || bone->lock_rot[2]) {
            vec3 e0 = mat4_to_euler_xyz(mat4_from_quat(x->bone_quat[b]));
            vec3 e = mat4_to_euler_compat(mat4_from_quat(bone->quat), e0);
            for (int k = 0; k < 3; k++)
                if (bone->lock_rot[k]) v3_set(&e, k, v3_get(e0, k));
            float q[4];
            quat_from_mat4(mat4_euler_xyz(e), q);
            const float* q0 = x->bone_quat[b];
            if (q[0] * q0[0] + q[1] * q0[1] + q[2] * q0[2] + q[3] * q0[3] < 0.0f)
                for (int k = 0; k < 4; k++) q[k] = -q[k];
            memcpy(bone->quat, q, sizeof q);
        }
        bone_limited(bone, &bone->loc, bone->quat, &bone->scale); // Affect Transform: the channel stops at the limit
        armature_update(a); // children of this bone see its new pose
    }
    armature_update(a);
}

static void apply_curve(Xform* x, const XformCtx* c, const View3D* v) {
    Curve* cu = ctx_curve(c);
    if (!cu || curve_point_count(cu) != x->cpt_count) return;
    mat4 model = object_matrix(ctx_object(c)), inv;
    if (!mat4_inverse(model, &inv)) return;
    mat4 lin;
    vec3 d;
    view3d_modal_xf(v, NULL, &lin, &d);
    int k = 0;
    for (int sp = 0; sp < cu->spline_count; sp++) {
        CurveSpline* s = &cu->splines[sp];
        for (int i = 0; i < s->count; i++, k++) {
            CurvePoint* p = &s->pts[i];
            const CurvePoint* o = &x->cpts[k];
            uint8_t f = curve_moving_parts(s, o);
            vec3 ctr = x->elem_center[k];
            p->co = (f & CURVE_SEL_KNOT) ? mat4_mul_point(inv, xf_point(ctr, lin, d, mat4_mul_point(model, o->co))) : o->co;
            p->h1 = (f & CURVE_SEL_H1) ? mat4_mul_point(inv, xf_point(ctr, lin, d, mat4_mul_point(model, o->h1))) : o->h1;
            p->h2 = (f & CURVE_SEL_H2) ? mat4_mul_point(inv, xf_point(ctr, lin, d, mat4_mul_point(model, o->h2))) : o->h2;
            p->ht1 = o->ht1, p->ht2 = o->ht2;
        }
    }
    curve_handles_test(cu); // a handle moved alone: auto becomes aligned, vector free (Blender's)
    curve_changed(cu);
}

void xform_apply(Xform* x, const XformCtx* c, const View3D* v) {
    if (v->modal == MODAL_NONE) return;
    switch (x->kind) {
    case XK_OBJECTS: apply_objects(x, c, v); break;
    case XK_MESH: apply_mesh(x, c, v); break;
    case XK_EDIT_BONES: apply_edit_bones(x, c, v); break;
    case XK_POSE: apply_pose(x, c, v); break;
    case XK_CURVE: apply_curve(x, c, v); break;
    default: break;
    }
    for (int k = 0; k < x->sub_count; k++) { // the other objects in Edit Mode
        XformCtx one = ctx_one(c, x->sub[k].object);
        xform_apply(&x->sub[k], &one, v);
    }
}

void xform_restore(Xform* x, const XformCtx* c) {
    Scene* s = c->s;
    switch (x->kind) {
    case XK_MESH: {
        Mesh* m = ctx_mesh(c);
        if (m && x->co_count == m->vert_count) {
            for (uint32_t k = 0; k < x->moved_count; k++) m->co[x->moved[k]] = x->co[x->moved[k]];
            mesh_update_positions_verts(m, x->moved, x->moved_count);
        }
        break;
    }
    case XK_CURVE: {
        Curve* cu = ctx_curve(c);
        if (cu && curve_point_count(cu) == x->cpt_count) {
            int k = 0;
            for (int sp = 0; sp < cu->spline_count; sp++)
                for (int i = 0; i < cu->splines[sp].count; i++) cu->splines[sp].pts[i] = x->cpts[k++];
            curve_changed(cu);
        }
        break;
    }
    case XK_EDIT_BONES:
    case XK_POSE: {
        Armature* a = ctx_armature(c, x->kind == XK_POSE ? MODE_POSE : MODE_EDIT);
        if (a && a->bone_count <= x->bone_cap) restore_bones(x, a, x->kind == XK_EDIT_BONES);
        scene_update_world(s);
        break;
    }
    case XK_OBJECTS:
        for (int i = 0; i < s->object_count && i < x->obj_cap; i++) {
            if (x->skip[i]) continue;
            s->objects[i].loc = x->loc[i];
            s->objects[i].rot = x->rot[i];
            s->objects[i].scale = x->scale[i];
        }
        scene_update_world(s);
        break;
    default: break;
    }
    for (int k = 0; k < x->sub_count; k++) {
        XformCtx one = ctx_one(c, x->sub[k].object);
        xform_restore(&x->sub[k], &one);
    }
}

void xform_free(Xform* x) {
    free_subs(x);
    free(x->elem_center), free(x->elem_local), free(x->elem_gimbal), free(x->elem_normal);
    free(x->loc), free(x->rot), free(x->scale), free(x->parent), free(x->skip);
    free(x->co), free(x->vert_elem), free(x->moved), free(x->fw);
    free(x->bone_loc), free(x->bone_scale), free(x->head), free(x->tail), free(x->bone_quat), free(x->roll), free(x->pose), free(x->pose_unfix);
    free(x->joint), free(x->moves);
    free(x->cpts);
    memset(x, 0, sizeof *x);
}

// ---------------------------------------------------------------------------
// Falloffs and the click action center (MR-D)
// ---------------------------------------------------------------------------

const char* falloff_type_name(int type) {
    static const char* names[FALLOFF_TYPE_COUNT] = { N_("Sem falloff"), N_("Radial (proporcional)"), N_("Linear") };
    return type >= 0 && type < FALLOFF_TYPE_COUNT ? names[type] : "";
}

const char* falloff_shape_name(int shape) {
    static const char* names[FALLOFF_SHAPE_COUNT] = { N_("Suave"), N_("Esfera"), N_("Raiz"), N_("Agudo"), N_("Linear"),
                                                      N_("Constante") };
    return shape >= 0 && shape < FALLOFF_SHAPE_COUNT ? names[shape] : "";
}

// Blender's proportional editing curves (t: 1 at full strength, 0 where it ends)
float falloff_shape_weight(int shape, float t) {
    t = clampf(t, 0.0f, 1.0f);
    switch (shape) {
    case FALLOFF_SPHERE: return sqrtf(2.0f * t - t * t);
    case FALLOFF_ROOT: return sqrtf(t);
    case FALLOFF_SHARP: return t * t;
    case FALLOFF_LIN: return t;
    case FALLOFF_CONSTANT: return t > 0.0f ? 1.0f : 0.0f;
    default: return 3.0f * t * t - 2.0f * t * t * t;
    }
}

// A hash grid of the selected vertices (cells of the radius) for the nearest selected one within the radius.
typedef struct FoGrid {
    float cell;
    uint32_t nb;      // buckets (power of 2)
    uint32_t* start;  // CSR bucket -> points
    vec3* pts;
} FoGrid;

static uint32_t fo_hash(int x, int y, int z, uint32_t nb) {
    uint32_t h = (uint32_t)x * 73856093u ^ (uint32_t)y * 19349663u ^ (uint32_t)z * 83492791u;
    return h & (nb - 1);
}

uint32_t xform_falloff_weights(const XformFalloff* f, const Mesh* m, mat4 model, float* w) {
    uint32_t n = m->vert_count, reach = 0;
    if (!f || f->type == FALLOFF_NONE) {
        for (uint32_t v = 0; v < n; v++) reach += (w[v] = m->vsel[v] ? 1.0f : 0.0f) > 0.0f;
        return reach;
    }
    if (f->type == FALLOFF_LINEAR) {
        vec3 dir = v3_sub(f->end, f->start);
        float l2 = v3_dot(dir, dir);
        for (uint32_t v = 0; v < n; v++) {
            if (!m->vsel[v]) {
                w[v] = 0.0f;
                continue;
            }
            float t = l2 > 1e-12f ? v3_dot(v3_sub(mat4_mul_point(model, m->co[v]), f->start), dir) / l2 : 0.0f;
            w[v] = falloff_shape_weight(f->shape, 1.0f - t);
            reach += w[v] > 0.0f;
        }
        return reach;
    }
    // radial: the distance to the nearest selected vertex
    float r = f->radius > 1e-6f ? f->radius : 1e-6f;
    uint32_t nsel = 0;
    for (uint32_t v = 0; v < n; v++) nsel += m->vsel[v];
    FoGrid g = { r, 1, NULL, NULL };
    while (g.nb < nsel * 2 && g.nb < (1u << 24)) g.nb <<= 1;
    g.start = calloc((size_t)g.nb + 1, sizeof *g.start);
    g.pts = malloc(sizeof *g.pts * (nsel ? nsel : 1));
    vec3* wp = malloc(sizeof *wp * (n ? n : 1));
    if (!g.start || !g.pts || !wp) {
        free(g.start), free(g.pts), free(wp);
        for (uint32_t v = 0; v < n; v++) reach += (w[v] = m->vsel[v] ? 1.0f : 0.0f) > 0.0f;
        return reach;
    }
    for (uint32_t v = 0; v < n; v++) wp[v] = mat4_mul_point(model, m->co[v]);
    for (uint32_t v = 0; v < n; v++)
        if (m->vsel[v]) g.start[fo_hash((int)floorf(wp[v].x / r), (int)floorf(wp[v].y / r), (int)floorf(wp[v].z / r), g.nb) + 1]++;
    for (uint32_t b = 0; b < g.nb; b++) g.start[b + 1] += g.start[b];
    {
        uint32_t* fill = malloc(sizeof *fill * g.nb);
        if (fill) {
            memcpy(fill, g.start, sizeof *fill * g.nb);
            for (uint32_t v = 0; v < n; v++)
                if (m->vsel[v]) g.pts[fill[fo_hash((int)floorf(wp[v].x / r), (int)floorf(wp[v].y / r), (int)floorf(wp[v].z / r), g.nb)]++] = wp[v];
            free(fill);
        }
    }
    for (uint32_t v = 0; v < n; v++) {
        if (m->vsel[v]) {
            w[v] = 1.0f;
            reach++;
            continue;
        }
        vec3 p = wp[v];
        int cx = (int)floorf(p.x / r), cy = (int)floorf(p.y / r), cz = (int)floorf(p.z / r);
        float best = r * r;
        bool any = false;
        for (int dz = -1; dz <= 1; dz++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dx = -1; dx <= 1; dx++) {
                    uint32_t b = fo_hash(cx + dx, cy + dy, cz + dz, g.nb);
                    for (uint32_t k = g.start[b]; k < g.start[b + 1]; k++) {
                        vec3 d = v3_sub(g.pts[k], p);
                        float d2 = v3_dot(d, d);
                        if (d2 < best) best = d2, any = true;
                    }
                }
        w[v] = any ? falloff_shape_weight(f->shape, 1.0f - sqrtf(best) / r) : 0.0f;
        reach += w[v] > 0.0f;
    }
    free(g.start), free(g.pts), free(wp);
    return reach;
}

bool xform_click_center(const Mesh* m, mat4 model, vec3 ray_o, vec3 ray_d, vec3* co, vec3 axes[3]) {
    mat4 inv;
    if (!m->face_count || !mat4_inverse(model, &inv)) return false;
    vec3 o = mat4_mul_point(inv, ray_o), d = mat4_mul_dir(inv, ray_d);
    float best = FLT_MAX;
    uint32_t bf = UINT32_MAX;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 a = m->co[m->loops[s]];
        for (uint32_t i = 1; i + 1 < n; i++) { // Moller-Trumbore over the face's fan
            vec3 b = m->co[m->loops[s + i]], c = m->co[m->loops[s + i + 1]];
            vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a), pv = v3_cross(d, e2);
            float det = v3_dot(e1, pv);
            if (fabsf(det) < 1e-12f) continue;
            float id = 1.0f / det;
            vec3 tv = v3_sub(o, a);
            float u = v3_dot(tv, pv) * id;
            if (u < 0.0f || u > 1.0f) continue;
            vec3 qv = v3_cross(tv, e1);
            float vv = v3_dot(d, qv) * id;
            if (vv < 0.0f || u + vv > 1.0f) continue;
            float t = v3_dot(e2, qv) * id;
            if (t > 0.0f && t < best) best = t, bf = f;
        }
    }
    if (bf == UINT32_MAX) return false;
    vec3 hit = v3_add(o, v3_scale(d, best));
    *co = mat4_mul_point(model, hit);
    vec3 nz = safe_norm(inverse_transpose(inv, mesh_face_normal(m, bf)));
    // X along the face's edge nearest the point
    uint32_t s = m->face_start[bf], n = m->face_size[bf];
    float bd = FLT_MAX;
    vec3 ex = v3(1, 0, 0);
    for (uint32_t i = 0; i < n; i++) {
        vec3 a = m->co[m->loops[s + i]], b = m->co[m->loops[s + (i + 1) % n]], ab = v3_sub(b, a);
        float l2 = v3_dot(ab, ab);
        float t = l2 > 0.0f ? clampf(v3_dot(v3_sub(hit, a), ab) / l2, 0.0f, 1.0f) : 0.0f;
        vec3 q = v3_sub(v3_add(a, v3_scale(ab, t)), hit);
        float dd = v3_dot(q, q);
        if (dd < bd && l2 > 0.0f) bd = dd, ex = mat4_mul_dir(model, ab);
    }
    ex = v3_sub(ex, v3_scale(nz, v3_dot(ex, nz)));
    if (v3_dot(ex, ex) < 1e-12f) ex = fabsf(nz.x) < 0.9f ? v3(1, 0, 0) : v3(0, 1, 0), ex = v3_sub(ex, v3_scale(nz, v3_dot(ex, nz)));
    ex = safe_norm(ex);
    axes[0] = ex;
    axes[1] = safe_norm(v3_cross(nz, ex));
    axes[2] = nz;
    return true;
}

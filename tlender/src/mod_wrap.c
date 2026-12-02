// Shrinkwrap and Lattice modifiers (plan item M7b): both only move the vertices.
//  - Shrinkwrap: each vertex goes to the target's surface (the nearest point, the nearest vertex or along a
//    direction), then keeps the offset from it by the snap mode, as Blender's modifier of the same name.
//  - Lattice: the vertices follow a cage of U x V x W control points; the cage at rest is the unit cube around the
//    lattice object's origin, and each vertex takes the displacement of the control points around it, blended
//    linearly, by a cardinal spline or by a B-spline (the three interpolations of Blender's lattice).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_mesh.h"
#include "mod_ops.h"
#include "retopo.h"

// --- Shrinkwrap -----------------------------------------------------------------------------------------------------

// Where the vertex ends for a point of the surface: `hit` with its normal n, the vertex at p, the offset `goal`.
static vec3 wrap_snap(vec3 p, vec3 hit, vec3 n, int mode, float goal) {
    vec3 d = v3_sub(p, hit);
    float dist = v3_len(d);
    float side = v3_dot(d, n) < 0.0f ? -1.0f : 1.0f;
    switch (mode) {
    case SHRINK_MODE_INSIDE:
    case SHRINK_MODE_OUTSIDE: {
        float s = mode == SHRINK_MODE_INSIDE ? -side : side;
        if (s * dist >= goal) return p; // already on its side, far enough
        if (dist > 1e-7f) return v3_add(hit, v3_scale(d, goal * s / dist));
        return v3_add(hit, v3_scale(n, mode == SHRINK_MODE_INSIDE ? -goal : goal));
    }
    case SHRINK_MODE_OUTSIDE_SURFACE:
        if (dist > 1e-7f) return v3_add(hit, v3_scale(d, goal * side / dist));
        return v3_add(hit, v3_scale(n, goal));
    case SHRINK_MODE_ABOVE_SURFACE: return v3_add(hit, v3_scale(n, goal));
    default: // On Surface: back towards where the vertex was
        if (goal != 0.0f && dist > 1e-7f) return v3_add(hit, v3_scale(d, goal / dist));
        return hit;
    }
}

// The surface's normal at a hit, as Blender's Shrinkwrap takes it for the offset: the target's vertex normals blended
// over the triangle (measured against Blender 5.3: also on a flat shaded target), so the offset surface has no steps
// at the target's edges. vn: the target's vertex normals in the object's space (NULL: the triangle's normal).
static vec3 wrap_normal(const RetopoSurface* s, const vec3* vn, uint32_t tri, vec3 hit, vec3 flat) {
    if (!vn || tri >= s->tri_count) return flat;
    uint32_t ia = s->tri[tri][0], ib = s->tri[tri][1], ic = s->tri[tri][2];
    vec3 a = s->p[ia], b = s->p[ib], c = s->p[ic];
    vec3 e0 = v3_sub(b, a), e1 = v3_sub(c, a), e2 = v3_sub(hit, a);
    float d00 = v3_dot(e0, e0), d01 = v3_dot(e0, e1), d11 = v3_dot(e1, e1), d20 = v3_dot(e2, e0), d21 = v3_dot(e2, e1);
    float den = d00 * d11 - d01 * d01;
    if (fabsf(den) < 1e-20f) return flat;
    float w1 = (d11 * d20 - d01 * d21) / den, w2 = (d00 * d21 - d01 * d20) / den, w0 = 1.0f - w1 - w2;
    vec3 n = v3_add(v3_scale(vn[ia], w0), v3_add(v3_scale(vn[ib], w1), v3_scale(vn[ic], w2)));
    return v3_len(n) > 1e-6f ? v3_norm(n) : flat;
}

// The nearest hit along dir from p within the limit; -1 none, also when the culling refuses that face (Blender tests
// the nearest hit only: a culled face stops the projection, it is not seen through). A ray that goes exactly through
// a vertex or an edge of the target can slip between its triangles: two rays a hair to the side say whether a nearer
// face was there.
static float wrap_ray(const RetopoSurface* s, vec3 p, vec3 dir, int cull, float limit, vec3* hit, vec3* n, uint32_t* tri) {
    float t = retopo_surface_ray(s, p, dir, hit, n, tri);
    vec3 side = fabsf(dir.x) < 0.7f ? v3(1, 0, 0) : v3(0, 1, 0);
    vec3 a = v3_norm(v3_cross(dir, side)), b = v3_cross(dir, a);
    float eps = 1e-5f * (s->diag > 0.0f ? s->diag : 1.0f);
    for (int k = 0; k < 2; k++) {
        vec3 o = v3_add(p, v3_scale(k ? b : a, eps)), h2, n2;
        uint32_t t2;
        float tj = retopo_surface_ray(s, o, dir, &h2, &n2, &t2);
        if (tj >= 0.0f && (t < 0.0f || tj < t - 100.0f * eps)) { // the straight ray missed a nearer face
            t = tj;
            *hit = v3_add(p, v3_scale(dir, tj));
            *n = n2;
            *tri = t2;
        }
    }
    if (t < 0.0f || (limit > 0.0f && t > limit)) return -1.0f;
    float facing = v3_dot(dir, *n); // < 0: the ray meets the face's front
    if ((cull == SHRINK_CULL_FRONT && facing < 0.0f) || (cull == SHRINK_CULL_BACK && facing > 0.0f)) return -1.0f;
    return t;
}

bool mod_shrinkwrap(const Mesh* in, Mesh* out, const ShrinkwrapSettings* ss, const Mesh* target, mat4 target_frame,
                    bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    if (!in->vert_count || !target || !target->face_count) return false;
    int g = ss->vgroup[0] ? mesh_vgroup_find(in, ss->vgroup) : -1;
    if (ss->vgroup[0] && g < 0) return false; // Blender: a group that is not there, nothing moves
    RetopoSurface surf;
    memset(&surf, 0, sizeof surf);
    if (!retopo_surface_build(&surf, target, target_frame)) return false;
    vec3* normals = NULL;
    bool axes = ss->project_axis & 7;
    if (ss->method == SHRINK_PROJECT && !axes) normals = mod_vertex_normals(in);
    vec3 axis = v3((ss->project_axis & 1) ? 1.0f : 0.0f, (ss->project_axis & 2) ? 1.0f : 0.0f, (ss->project_axis & 4) ? 1.0f : 0.0f);
    if (axes) axis = v3_norm(axis);
    // the target's vertex normals in the object's space, for the offset (the surface keeps the mesh's vertex order)
    vec3* tnormals = ss->method != SHRINK_NEAREST_VERTEX && surf.vert_count == target->vert_count ? mod_vertex_normals(target) : NULL;
    for (uint32_t v = 0; tnormals && v < target->vert_count; v++) {
        vec3 tn = mat4_mul_dir(target_frame, tnormals[v]);
        tnormals[v] = v3_len(tn) > 1e-12f ? v3_norm(tn) : tnormals[v];
    }
    if (!mod_deform_begin(out, in)) {
        retopo_surface_free(&surf);
        free(normals);
        free(tnormals);
        return false;
    }
    bool moved = false;
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = 1.0f;
        if (g >= 0) w = in->vgroups[g].w ? in->vgroups[g].w[v] : 0.0f;
        if (ss->invert_vgroup && g >= 0) w = 1.0f - w;
        if (w <= 0.0f) continue;
        vec3 p = in->co[v], hit, n, np = p;
        uint32_t tri = UINT32_MAX;
        if (ss->method == SHRINK_NEAREST_VERTEX) {
            float best = FLT_MAX;
            uint32_t bi = UINT32_MAX;
            // the nearest surface point bounds the search: no vertex nearer than it; then the vertices of its triangle
            // and, when another could be nearer, all of them
            if (retopo_surface_nearest(&surf, p, FLT_MAX, &hit, &n, &tri) && tri < surf.tri_count) {
                for (int k = 0; k < 3; k++) {
                    float d = v3_len(v3_sub(surf.p[surf.tri[tri][k]], p));
                    if (d < best) best = d, bi = surf.tri[tri][k];
                }
            }
            for (uint32_t i = 0; i < surf.vert_count; i++) {
                vec3 q = surf.p[i];
                if (fabsf(q.x - p.x) >= best || fabsf(q.y - p.y) >= best || fabsf(q.z - p.z) >= best) continue;
                float d = v3_len(v3_sub(q, p));
                if (d < best) best = d, bi = i;
            }
            if (bi == UINT32_MAX) continue;
            float f = w;
            if (ss->offset != 0.0f && best > 1e-7f) f *= (best - ss->offset) / best; // stops `offset` short of the vertex
            np = v3_add(p, v3_scale(v3_sub(surf.p[bi], p), f));
            w = 1.0f; // the weight is in f already
        } else if (ss->method == SHRINK_PROJECT) {
            vec3 dir = axes ? axis : (normals ? normals[v] : v3(0, 0, 1));
            if (v3_len(dir) < 1e-6f) continue;
            float best = -1.0f;
            vec3 bh = p, bn = dir;
            uint32_t bt = UINT32_MAX;
            for (int side = 0; side < 2; side++) {
                if (!(side ? ss->negative : ss->positive)) continue;
                vec3 d = side ? v3_scale(dir, -1.0f) : dir;
                float t = wrap_ray(&surf, p, d, ss->cull, ss->project_limit, &hit, &n, &tri);
                if (t >= 0.0f && (best < 0.0f || t < best)) best = t, bh = hit, bn = n, bt = tri;
            }
            if (best < 0.0f) continue;
            np = wrap_snap(p, bh, wrap_normal(&surf, tnormals, bt, bh, bn), ss->mode, ss->offset);
        } else { // the nearest surface point
            if (!retopo_surface_nearest(&surf, p, FLT_MAX, &hit, &n, &tri)) continue;
            np = wrap_snap(p, hit, wrap_normal(&surf, tnormals, tri, hit, n), ss->mode, ss->offset);
        }
        out->co[v] = v3_add(p, v3_scale(v3_sub(np, p), w));
        moved = true;
    }
    retopo_surface_free(&surf);
    free(normals);
    free(tnormals);
    return mod_deform_end(out, moved);
}

// --- Lattice --------------------------------------------------------------------------------------------------------

void lattice_rest_point(int u, int v, int w, int nu, int nv, int nw, vec3* out) {
    out->x = nu > 1 ? -0.5f + (float)u / (float)(nu - 1) : 0.0f;
    out->y = nv > 1 ? -0.5f + (float)v / (float)(nv - 1) : 0.0f;
    out->z = nw > 1 ? -0.5f + (float)w / (float)(nw - 1) : 0.0f;
}

// The four weights of the control points around a position t in 0..1 between the second and the third.
static void lattice_weights(float t, int interp, float w[4]) {
    float t2 = t * t, t3 = t2 * t;
    if (interp == LATTICE_BSPLINE) {
        w[0] = (1.0f - 3.0f * t + 3.0f * t2 - t3) / 6.0f;
        w[1] = (3.0f * t3 - 6.0f * t2 + 4.0f) / 6.0f;
        w[2] = (-3.0f * t3 + 3.0f * t2 + 3.0f * t + 1.0f) / 6.0f;
        w[3] = t3 / 6.0f;
    } else if (interp == LATTICE_CARDINAL) {
        const float fc = 0.71f;
        w[0] = -fc * t3 + 2.0f * fc * t2 - fc * t;
        w[1] = (2.0f - fc) * t3 + (fc - 3.0f) * t2 + 1.0f;
        w[2] = (fc - 2.0f) * t3 + (3.0f - 2.0f * fc) * t2 + fc * t;
        w[3] = fc * t3 - fc * t2;
    } else {
        w[0] = 0.0f, w[1] = 1.0f - t, w[2] = t, w[3] = 0.0f;
    }
}

static void lattice_axis(float x, int n, int interp, int idx[4], float w[4]) {
    if (n <= 1) { // one layer: its points alone
        idx[0] = idx[1] = idx[2] = idx[3] = 0;
        w[0] = w[2] = w[3] = 0.0f, w[1] = 1.0f;
        return;
    }
    float u = (x + 0.5f) * (float)(n - 1);
    int ui = (int)floorf(u);
    lattice_weights(u - (float)ui, interp, w);
    for (int k = 0; k < 4; k++) {
        int i = ui - 1 + k;
        idx[k] = i < 0 ? 0 : i >= n ? n - 1 : i; // outside the cage: its border's points
    }
}

bool mod_lattice(const Mesh* in, Mesh* out, const LatticeSettings* ls, const vec3* points, int nu, int nv, int nw,
                 int interp, mat4 lattice_frame, bool keep_groups) {
    (void)keep_groups;
    memset(out, 0, sizeof *out);
    if (!in->vert_count || !points || nu < 1 || nv < 1 || nw < 1 || ls->strength == 0.0f) return false;
    int g = ls->vgroup[0] ? mesh_vgroup_find(in, ls->vgroup) : -1;
    if (ls->vgroup[0] && g < 0) return false;
    mat4 to_lattice;
    if (!mat4_inverse(lattice_frame, &to_lattice)) return false;
    size_t total = (size_t)nu * (size_t)nv * (size_t)nw;
    vec3* disp = malloc(sizeof *disp * total); // each control point's displacement from its place at rest
    if (!disp) return false;
    bool any = false;
    for (int w = 0; w < nw; w++)
        for (int v = 0; v < nv; v++)
            for (int u = 0; u < nu; u++) {
                size_t i = (size_t)u + (size_t)v * (size_t)nu + (size_t)w * (size_t)nu * (size_t)nv;
                vec3 rest;
                lattice_rest_point(u, v, w, nu, nv, nw, &rest);
                disp[i] = v3_sub(points[i], rest);
                any = any || v3_len(disp[i]) > 0.0f;
            }
    if (!any) {
        free(disp);
        return false;
    }
    if (!mod_deform_begin(out, in)) {
        free(disp);
        return false;
    }
    int iu = (interp >> 0) & 3, iv = (interp >> 2) & 3, iw = (interp >> 4) & 3;
    for (uint32_t k = 0; k < in->vert_count; k++) {
        float wt = ls->strength;
        if (g >= 0) {
            float gw = in->vgroups[g].w ? in->vgroups[g].w[k] : 0.0f;
            wt *= ls->invert_vgroup ? 1.0f - gw : gw;
        }
        if (wt == 0.0f) continue;
        vec3 p = mat4_mul_point(to_lattice, in->co[k]);
        int xu[4], xv[4], xw[4];
        float fu[4], fv[4], fw[4];
        lattice_axis(p.x, nu, iu, xu, fu);
        lattice_axis(p.y, nv, iv, xv, fv);
        lattice_axis(p.z, nw, iw, xw, fw);
        vec3 d = v3(0, 0, 0);
        for (int c = 0; c < 4; c++) {
            if (fw[c] == 0.0f) continue;
            for (int b = 0; b < 4; b++) {
                if (fv[b] == 0.0f) continue;
                for (int a = 0; a < 4; a++) {
                    float f = fu[a] * fv[b] * fw[c];
                    if (f == 0.0f) continue;
                    size_t i = (size_t)xu[a] + (size_t)xv[b] * (size_t)nu + (size_t)xw[c] * (size_t)nu * (size_t)nv;
                    d = v3_add(d, v3_scale(disp[i], f));
                }
            }
        }
        out->co[k] = mat4_mul_point(lattice_frame, v3_add(p, v3_scale(d, wt)));
    }
    free(disp);
    return mod_deform_end(out, true);
}

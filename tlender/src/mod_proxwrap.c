// Proximity Wrap deformer (plan item I21): the mesh follows the surface of a driver mesh by nearness, with no weights
// to paint and no binding data to keep. Two shapes of the driver take part, with the same vertices: the rest (its mesh
// before any deformation, where its object was when the modifier was bound) and the driver as it is now. Each vertex
// finds the nearest point of the rest surface and a frame there (the surface's normal blended from the vertex normals,
// a tangent along the triangle's first edge); the same point of the same triangle and the same frame are found on the
// driver now, and the vertex goes by the mode:
//  - Offset: it keeps its place in that frame (the distance to the surface and the side it was on);
//  - Snap: it lands on the surface;
//  - Rigid: every connected piece of the mesh moves as one solid, by the frame under the middle of the piece (buttons,
//    armor plates, eyelashes).
// Falloff Distance fades the pull with the rest distance to the driver (0: the whole mesh follows); Smooth Iterations
// smooths the motion over the mesh's edges, which hides the driver's facets.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_deform.h"
#include "mod_mesh.h"
#include "mod_ops.h"
#include "retopo.h"

// Vertex normals of a triangle soup at given positions (each triangle's area-weighted normal summed, then unit length).
static void pw_normals(const vec3* p, uint32_t nv, const uint32_t (*tri)[3], uint32_t nt, vec3* n) {
    memset(n, 0, sizeof *n * nv);
    for (uint32_t t = 0; t < nt; t++) {
        vec3 fn = v3_cross(v3_sub(p[tri[t][1]], p[tri[t][0]]), v3_sub(p[tri[t][2]], p[tri[t][0]]));
        for (int k = 0; k < 3; k++) n[tri[t][k]] = v3_add(n[tri[t][k]], fn);
    }
    for (uint32_t v = 0; v < nv; v++) {
        float l = v3_len(n[v]);
        n[v] = l > 1e-20f ? v3_scale(n[v], 1.0f / l) : v3(0, 0, 1);
    }
}

typedef struct PwFrame {
    vec3 o, x, y, z;
} PwFrame;

// The frame on triangle t of a surface (positions p, vertex normals n) at the barycentric place w.
static PwFrame pw_frame(const vec3* p, const vec3* n, const uint32_t tri[3], const float w[3]) {
    vec3 a = p[tri[0]], b = p[tri[1]], c = p[tri[2]];
    PwFrame f;
    f.o = v3_add(v3_scale(a, w[0]), v3_add(v3_scale(b, w[1]), v3_scale(c, w[2])));
    vec3 flat = v3_cross(v3_sub(b, a), v3_sub(c, a));
    vec3 z = v3_add(v3_scale(n[tri[0]], w[0]), v3_add(v3_scale(n[tri[1]], w[1]), v3_scale(n[tri[2]], w[2])));
    if (v3_len(z) < 1e-6f) z = flat;
    f.z = v3_len(z) > 1e-20f ? v3_norm(z) : v3(0, 0, 1);
    vec3 x = v3_sub(b, a);
    x = v3_sub(x, v3_scale(f.z, v3_dot(x, f.z)));
    if (v3_len(x) < 1e-12f) {
        x = v3_sub(c, a);
        x = v3_sub(x, v3_scale(f.z, v3_dot(x, f.z)));
    }
    if (v3_len(x) < 1e-12f) x = fabsf(f.z.x) < 0.7f ? v3_cross(f.z, v3(1, 0, 0)) : v3_cross(f.z, v3(0, 1, 0));
    f.x = v3_norm(x);
    f.y = v3_cross(f.z, f.x);
    return f;
}

// Barycentric coordinates of a point of the triangle's plane.
static void pw_bary(vec3 a, vec3 b, vec3 c, vec3 h, float w[3]) {
    vec3 e0 = v3_sub(b, a), e1 = v3_sub(c, a), e2 = v3_sub(h, a);
    float d00 = v3_dot(e0, e0), d01 = v3_dot(e0, e1), d11 = v3_dot(e1, e1), d20 = v3_dot(e2, e0), d21 = v3_dot(e2, e1);
    float den = d00 * d11 - d01 * d01;
    if (fabsf(den) < 1e-30f) {
        w[0] = 1.0f, w[1] = w[2] = 0.0f;
        return;
    }
    w[1] = (d11 * d20 - d01 * d21) / den;
    w[2] = (d00 * d21 - d01 * d20) / den;
    w[0] = 1.0f - w[1] - w[2];
}

// p carried from the rest frame to the frame now.
static vec3 pw_carry(const PwFrame* r, const PwFrame* n, vec3 p) {
    vec3 d = v3_sub(p, r->o);
    float x = v3_dot(d, r->x), y = v3_dot(d, r->y), z = v3_dot(d, r->z);
    return v3_add(n->o, v3_add(v3_scale(n->x, x), v3_add(v3_scale(n->y, y), v3_scale(n->z, z))));
}

bool mod_proxwrap(const Mesh* in, Mesh* out, const ProxWrapSettings* ps, const Mesh* driver_rest, mat4 bind_frame,
                  const Mesh* driver_now, mat4 now_frame, bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    uint32_t nv = in->vert_count;
    if (!nv || !ps->bound || ps->envelope == 0.0f || !driver_rest || !driver_now || !driver_rest->face_count) return false;
    if (driver_rest->vert_count != driver_now->vert_count) return false; // the driver's stack made other vertices
    int g = dfm_group(in, ps->vgroup);
    if (g == -2) return false;
    RetopoSurface surf;
    memset(&surf, 0, sizeof surf);
    if (!retopo_surface_build(&surf, driver_rest, bind_frame)) return false;
    uint32_t dn = surf.vert_count;
    vec3* now = dn == driver_rest->vert_count ? malloc(sizeof *now * (dn ? dn : 1)) : NULL;
    vec3* nrest = malloc(sizeof *nrest * (dn ? dn : 1));
    vec3* nnow = malloc(sizeof *nnow * (dn ? dn : 1));
    vec3* motion = calloc(nv, sizeof *motion);
    bool ok = now && nrest && nnow && motion;
    DfmAdjacency adj;
    memset(&adj, 0, sizeof adj);
    bool need_adj = ps->mode == PWRAP_RIGID || ps->smooth > 0;
    if (ok && need_adj) ok = dfm_adjacency(in, &adj);
    if (ok) {
        for (uint32_t i = 0; i < dn; i++) now[i] = mat4_mul_point(now_frame, driver_now->co[i]);
        pw_normals(surf.p, dn, (const uint32_t (*)[3])surf.tri, surf.tri_count, nrest);
        pw_normals(now, dn, (const uint32_t (*)[3])surf.tri, surf.tri_count, nnow);
    }
    float limit = ps->falloff > 0.0f ? ps->falloff : FLT_MAX;
    if (ok && ps->mode == PWRAP_RIGID) {
        // the connected pieces, each carried whole by the frame under its middle
        uint32_t* piece = malloc(sizeof *piece * nv);
        uint32_t* stack = malloc(sizeof *stack * nv);
        ok = piece && stack;
        for (uint32_t v = 0; ok && v < nv; v++) piece[v] = UINT32_MAX;
        for (uint32_t seed = 0; ok && seed < nv; seed++) {
            if (piece[seed] != UINT32_MAX) continue;
            uint32_t top = 0, count = 0;
            double sum[3] = { 0, 0, 0 };
            stack[top++] = seed;
            piece[seed] = seed;
            while (top) { // flood the piece, its vertices marked with the seed
                uint32_t v = stack[--top];
                sum[0] += in->co[v].x, sum[1] += in->co[v].y, sum[2] += in->co[v].z;
                count++;
                for (uint32_t k = adj.start[v]; k < adj.start[v + 1]; k++)
                    if (piece[adj.nbr[k]] == UINT32_MAX) piece[adj.nbr[k]] = seed, stack[top++] = adj.nbr[k];
            }
            vec3 mid = v3((float)(sum[0] / count), (float)(sum[1] / count), (float)(sum[2] / count)), hit, hn;
            uint32_t tri = UINT32_MAX;
            if (!retopo_surface_nearest(&surf, mid, FLT_MAX, &hit, &hn, &tri) || tri >= surf.tri_count) continue;
            float dist = v3_len(v3_sub(mid, hit));
            if (dist > limit) continue;
            float f = ps->falloff > 0.0f ? dfm_falloff(ps->falloff_curve, dist / ps->falloff) : 1.0f;
            float bw[3];
            pw_bary(surf.p[surf.tri[tri][0]], surf.p[surf.tri[tri][1]], surf.p[surf.tri[tri][2]], hit, bw);
            PwFrame fr = pw_frame(surf.p, nrest, surf.tri[tri], bw), fn = pw_frame(now, nnow, surf.tri[tri], bw);
            for (uint32_t v = seed; v < nv; v++) // the piece's vertices come after its seed
                if (piece[v] == seed) motion[v] = v3_scale(v3_sub(pw_carry(&fr, &fn, in->co[v]), in->co[v]), f);
        }
        free(piece);
        free(stack);
    } else if (ok) {
        for (uint32_t v = 0; v < nv; v++) {
            vec3 p = in->co[v], hit, hn;
            uint32_t tri = UINT32_MAX;
            if (!retopo_surface_nearest(&surf, p, limit, &hit, &hn, &tri) || tri >= surf.tri_count) continue;
            float dist = v3_len(v3_sub(p, hit));
            if (dist > limit) continue;
            float f = ps->falloff > 0.0f ? dfm_falloff(ps->falloff_curve, dist / ps->falloff) : 1.0f;
            if (f == 0.0f) continue;
            float bw[3];
            pw_bary(surf.p[surf.tri[tri][0]], surf.p[surf.tri[tri][1]], surf.p[surf.tri[tri][2]], hit, bw);
            PwFrame fn = pw_frame(now, nnow, surf.tri[tri], bw);
            vec3 q = fn.o; // Snap
            if (ps->mode != PWRAP_SNAP) {
                PwFrame fr = pw_frame(surf.p, nrest, surf.tri[tri], bw);
                q = pw_carry(&fr, &fn, p);
            }
            motion[v] = v3_scale(v3_sub(q, p), f);
        }
        if (ps->smooth > 0) {
            vec3* tmp = malloc(sizeof *tmp * nv);
            if (tmp) dfm_smooth(&adj, motion, tmp, ps->smooth > 100 ? 100 : ps->smooth, 0.5f, NULL);
            free(tmp);
        }
    }
    if (ok) {
        ok = mod_deform_begin(out, in);
    }
    bool moved = false;
    for (uint32_t v = 0; ok && v < nv; v++) {
        float w = ps->envelope * dfm_weight(in, g, ps->invert_vgroup, v);
        vec3 d = motion[v];
        if (w == 0.0f || (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f)) continue;
        out->co[v] = v3_add(in->co[v], v3_scale(d, w));
        moved = true;
    }
    free(now);
    free(nrest);
    free(nnow);
    free(motion);
    dfm_adjacency_free(&adj);
    retopo_surface_free(&surf);
    return mod_deform_end(out, ok && moved);
}

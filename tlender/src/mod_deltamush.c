// Delta Mush deformer (plan item I21), after the published technique (Mancewicz, Derksen, Rijpkema and Wilson, "Delta
// Mush: smoothing deformations while preserving detail", 2014): what the stages before it did to the mesh (an Armature
// with rough weights, say) is smoothed, and the detail the smoothing would wash away is put back.
//  - at rest (the object's mesh before any deformation) the mesh is smoothed and each vertex keeps its "delta": where
//    it is relative to its smoothed self, written in a frame that rides on the smoothed surface (the normal, a tangent
//    towards a fixed neighbor, and their cross product);
//  - the deformed mesh is smoothed the same way, the same frame is built on it, and each vertex goes to its smoothed
//    self plus its delta in that frame.
// A mesh that was not deformed, or only moved rigidly, comes out as it went in; where the deformation creased or
// collapsed the surface, the smoothing spreads it and the delta brings the shape back on top.
// The smoothing is a Laplacian one: each pass moves every vertex towards the average of its neighbors (by edges) by
// Smooth Amount. This file also holds the adjacency and the smoothing the other studio deformers use.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mod_deform.h"
#include "mod_mesh.h"
#include "mod_ops.h"

bool dfm_adjacency(const Mesh* m, DfmAdjacency* a) {
    memset(a, 0, sizeof *a);
    uint32_t nv = m->vert_count;
    a->start = calloc((size_t)nv + 1, sizeof *a->start);
    if (!a->start) return false;
    for (int pass = 0; pass < 2; pass++) { // count, then fill
        for (uint32_t e = 0; e < m->edge_count + m->loose_count; e++) {
            const uint32_t* p = e < m->edge_count ? m->edges[e] : m->loose[e - m->edge_count];
            if (p[0] >= nv || p[1] >= nv || p[0] == p[1]) continue;
            if (pass == 0) {
                a->start[p[0] + 1]++;
                a->start[p[1] + 1]++;
            } else {
                a->nbr[a->start[p[0]]++] = p[1];
                a->nbr[a->start[p[1]]++] = p[0];
            }
        }
        if (pass == 0) {
            for (uint32_t v = 0; v < nv; v++) a->start[v + 1] += a->start[v];
            a->nbr = malloc(sizeof *a->nbr * (a->start[nv] ? a->start[nv] : 1));
            if (!a->nbr) {
                dfm_adjacency_free(a);
                return false;
            }
        } else { // the fill moved each start to its end: shift back
            for (uint32_t v = nv; v > 0; v--) a->start[v] = a->start[v - 1];
            a->start[0] = 0;
        }
    }
    a->vert_count = nv;
    return true;
}

void dfm_adjacency_free(DfmAdjacency* a) {
    free(a->start);
    free(a->nbr);
    memset(a, 0, sizeof *a);
}

void dfm_smooth(const DfmAdjacency* a, vec3* co, vec3* tmp, int iterations, float amount, const uint8_t* pin) {
    for (int it = 0; it < iterations; it++) {
        for (uint32_t v = 0; v < a->vert_count; v++) {
            uint32_t n = a->start[v + 1] - a->start[v];
            if (!n || (pin && pin[v])) {
                tmp[v] = co[v];
                continue;
            }
            vec3 avg = v3(0, 0, 0);
            for (uint32_t k = a->start[v]; k < a->start[v + 1]; k++) avg = v3_add(avg, co[a->nbr[k]]);
            avg = v3_scale(avg, 1.0f / (float)n);
            tmp[v] = v3_add(co[v], v3_scale(v3_sub(avg, co[v]), amount));
        }
        memcpy(co, tmp, sizeof *co * a->vert_count);
    }
}

// Unnormalized vertex normals of the mesh's faces at other positions (each face's area-weighted normal summed onto its
// vertices): depends on the positions and the topology only.
static void dm_normals(const Mesh* m, const vec3* co, vec3* n) {
    memset(n, 0, sizeof *n * m->vert_count);
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], c = m->face_size[f];
        vec3 fn = v3(0, 0, 0);
        for (uint32_t k = 0; k < c; k++) { // Newell's sum
            vec3 p = co[m->loops[s + k]], q = co[m->loops[s + (k + 1) % c]];
            fn.x += (p.y - q.y) * (p.z + q.z);
            fn.y += (p.z - q.z) * (p.x + q.x);
            fn.z += (p.x - q.x) * (p.y + q.y);
        }
        for (uint32_t k = 0; k < c; k++) n[m->loops[s + k]] = v3_add(n[m->loops[s + k]], fn);
    }
}

// The frame riding on the surface at vertex v: z the normal, x towards the first neighbor that is not along the normal.
// False where there is none (a loose vertex, a vertex of no face): the delta then stays in the object's axes.
static bool dm_frame(const DfmAdjacency* a, const vec3* co, const vec3* normals, uint32_t v, vec3 f[3]) {
    float nl = v3_len(normals[v]);
    if (nl < 1e-20f) return false;
    vec3 n = v3_scale(normals[v], 1.0f / nl);
    for (uint32_t k = a->start[v]; k < a->start[v + 1]; k++) {
        vec3 t = v3_sub(co[a->nbr[k]], co[v]);
        t = v3_sub(t, v3_scale(n, v3_dot(t, n)));
        float tl = v3_len(t);
        if (tl < 1e-12f) continue;
        f[0] = v3_scale(t, 1.0f / tl);
        f[1] = v3_cross(n, f[0]);
        f[2] = n;
        return true;
    }
    return false;
}

bool mod_deltamush(const Mesh* in, Mesh* out, const DeltaMushSettings* ds, const vec3* rest, bool keep_groups) {
    (void)keep_groups; // the copy carries everything
    memset(out, 0, sizeof *out);
    uint32_t nv = in->vert_count;
    if (!nv || !rest || ds->envelope == 0.0f || ds->iterations <= 0 || ds->smooth <= 0.0f) return false;
    int g = dfm_group(in, ds->vgroup);
    if (g == -2) return false;
    DfmAdjacency adj;
    if (!dfm_adjacency(in, &adj)) return false;
    vec3* sr = malloc(sizeof *sr * nv);  // the rest, smoothed
    vec3* sd = malloc(sizeof *sd * nv);  // the deformed input, smoothed
    vec3* tmp = malloc(sizeof *tmp * nv);
    vec3* nr = malloc(sizeof *nr * nv);
    vec3* nd = malloc(sizeof *nd * nv);
    uint8_t* pin = NULL;
    bool ok = sr && sd && tmp && nr && nd;
    if (ok && ds->pin_border) { // the vertices of the open borders stay where the deformation put them
        EdgeFaces ef;
        pin = calloc(nv, 1);
        if (pin && mod_edge_faces(in, &ef)) {
            for (uint32_t e = 0; e < in->edge_count; e++)
                if (ef.uses[e] == 1) pin[in->edges[e][0]] = pin[in->edges[e][1]] = 1;
            mod_edge_faces_free(&ef);
        }
    }
    if (ok) {
        float amount = ds->smooth > 1.0f ? 1.0f : ds->smooth;
        memcpy(sr, rest, sizeof *sr * nv);
        memcpy(sd, in->co, sizeof *sd * nv);
        dfm_smooth(&adj, sr, tmp, ds->iterations, amount, pin);
        dfm_smooth(&adj, sd, tmp, ds->iterations, amount, pin);
        dm_normals(in, sr, nr);
        dm_normals(in, sd, nd);
        ok = mod_deform_begin(out, in);
    }
    bool moved = false;
    for (uint32_t v = 0; ok && v < nv; v++) {
        float w = ds->envelope * dfm_weight(in, g, ds->invert_vgroup, v);
        if (w == 0.0f) continue;
        vec3 delta = v3_sub(rest[v], sr[v]), fr[3], fd[3], p;
        if (dm_frame(&adj, sr, nr, v, fr) && dm_frame(&adj, sd, nd, v, fd)) {
            float x = v3_dot(delta, fr[0]), y = v3_dot(delta, fr[1]), z = v3_dot(delta, fr[2]);
            delta = v3_add(v3_scale(fd[0], x), v3_add(v3_scale(fd[1], y), v3_scale(fd[2], z)));
        }
        p = v3_add(sd[v], v3_scale(delta, ds->displacement));
        vec3 d = v3_sub(p, in->co[v]);
        if (d.x == 0.0f && d.y == 0.0f && d.z == 0.0f) continue;
        out->co[v] = v3_add(in->co[v], v3_scale(d, w));
        moved = true;
    }
    free(sr);
    free(sd);
    free(tmp);
    free(nr);
    free(nd);
    free(pin);
    dfm_adjacency_free(&adj);
    return mod_deform_end(out, ok && moved);
}

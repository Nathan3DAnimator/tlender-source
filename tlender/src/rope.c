// Ropes, cables and hoses (cloth.h): a mesh whose loose edges are the center lines, simulated by the cloth solver
// (cloth_solver.h) as a chain of vertices with springs: one per edge at its rest length (stretch) and one across each
// pair of edges meeting at a vertex (bending, the "bend springs" of Blender's hair and of Houdini Vellum's string
// constraints when the bend is soft); the colliders keep the rope's radius away. The stage outputs a tube around the
// simulated lines (parallel transport frames: no twisting of the tube by the frames themselves), or the lines.
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "cloth.h"
#include "curve.h"
#include "mesh.h"
#include "scene.h"

bool rope_mesh_from_points(Mesh* m, const vec3* pts, int count) {
    if (count < 2) return false;
    mesh_free(m);
    mesh_reset(m);
    for (int k = 0; k < count; k++) mesh_add_vert(m, pts[k]);
    for (int k = 0; k + 1 < count; k++) mesh_add_loose_edge(m, (uint32_t)k, (uint32_t)(k + 1));
    mesh_rebuild(m);
    return true;
}

int rope_points_from_curve(const Scene* s, int object, vec3* out, int cap) {
    if (object < 0 || object >= s->object_count) return 0;
    const Object* o = &s->objects[object];
    if (o->type != OBJ_CURVE || o->curve < 0 || o->curve >= s->curve_cap || !s->curves[o->curve].used) return 0;
    const Curve* cu = &s->curves[o->curve];
    CurveFrame* fr = malloc(sizeof *fr * (size_t)cap);
    if (!fr) return 0;
    int n = curve_spline_frames(cu, 0, fr, cap);
    mat4 w = object_matrix(o);
    for (int k = 0; k < n && k < cap; k++) out[k] = mat4_mul_point(w, fr[k].pos);
    free(fr);
    return n < cap ? n : cap;
}

int rope_chains(const Mesh* m, uint32_t* order, int* starts, int cap_chains) {
    int n = (int)m->vert_count, ne = (int)m->loose_count;
    if (!n || !ne) return 0;
    // vertex -> its loose edges (at most 2 used: a chain; a vertex of 3+ edges ends the chains there)
    int* deg = calloc((size_t)n, sizeof *deg);
    int(*nb)[2] = malloc(sizeof *nb * (size_t)n);
    uint8_t* used = calloc((size_t)n, 1);
    int chains = 0, at = 0;
    if (!deg || !nb || !used) goto done;
    for (int i = 0; i < n; i++) nb[i][0] = nb[i][1] = -1;
    for (int e = 0; e < ne; e++) {
        uint32_t a = m->loose[e][0], b = m->loose[e][1];
        if (a >= (uint32_t)n || b >= (uint32_t)n || a == b) continue;
        if (deg[a] < 2) nb[a][deg[a]] = (int)b;
        if (deg[b] < 2) nb[b][deg[b]] = (int)a;
        deg[a]++;
        deg[b]++;
    }
    // open chains from their ends first, then the closed ones
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n && chains < cap_chains; i++) {
            if (used[i] || deg[i] == 0 || (pass == 0 && deg[i] != 1)) continue;
            starts[chains++] = at;
            int prev = -1, v = i;
            while (v >= 0 && !used[v]) {
                used[v] = 1;
                order[at++] = (uint32_t)v;
                int nx = nb[v][0] == prev ? nb[v][1] : nb[v][0];
                if (deg[v] > 2 && prev >= 0) break;
                prev = v;
                v = nx;
            }
        }
    starts[chains] = at;
done:
    free(deg);
    free(nb);
    free(used);
    return chains;
}

ClothMaterial rope_material(const RopeSettings* r) {
    ClothMaterial m;
    memset(&m, 0, sizeof m);
    m.damp_stretch = 0.02f * r->damping;
    m.damp_bend = 0.1f * r->damping; // the bending's (ck_line_bend): a rope's internal friction is mostly in bending
    m.air = 0.02f * r->air_damping;
    m.pin_stiffness = 0.0f;
    m.collide_distance = r->radius;
    m.friction = 0.1f * 10.0f * r->friction; // Blender's cloth friction scale (0.1 x) on a 0..1 rope friction
    m.collide_damping = 0.0f;
    m.collide_objects = r->use_collision;
    return m;
}

// The axial stiffness (N) and the bending share: from the 0..1 settings to a range that stays a rope (stiff steel
// cable to a string); the solver takes the substeps the stiffest needs.
#define ROPE_EA_MIN 50.0f
#define ROPE_EA_MAX 50000.0f
#define ROPE_BEND_LREF 0.03f

int rope_springs(const Mesh* m, const RopeSettings* r, const vec3* rest, uint32_t (*out)[2], float* k, uint8_t* stretch, int32_t* mid, float* mass,
                 int cap) {
    int n = (int)m->vert_count;
    uint32_t* order = malloc(sizeof *order * (size_t)(n ? n : 1));
    int* starts = malloc(sizeof *starts * (size_t)(n + 2));
    int count = 0;
    if (!order || !starts) goto done;
    int chains = rope_chains(m, order, starts, n);
    for (int i = 0; i < n; i++) mass[i] = 0.0f;
    float ea = ROPE_EA_MIN + (ROPE_EA_MAX - ROPE_EA_MIN) * r->stretch_stiffness * r->stretch_stiffness;
    // the bending stiffness EI (N m^2): a share of the axial stiffness over a reference length, so it does not change
    // with the resolution (each element: k = EI / l^3, l the mean of its two edges; ck_line_bend)
    float ei = (r->bend_stiffness * r->bend_stiffness * 0.02f + 1e-6f) * ea * ROPE_BEND_LREF * ROPE_BEND_LREF;
    float twist = r->twist_stiffness * r->twist_stiffness * 0.005f;
    for (int c = 0; c < chains; c++) {
        int a = starts[c], b = starts[c + 1];
        for (int q = a; q + 1 < b && count < cap; q++) { // stretch
            uint32_t i = order[q], j = order[q + 1];
            float L = fmaxf(v3_len(v3_sub(rest[i], rest[j])), 1e-5f);
            out[count][0] = i;
            out[count][1] = j;
            if (stretch) stretch[count] = 1;
            if (mid) mid[count] = -1;
            k[count++] = ea / L;
            float mh = 0.5f * r->mass_per_meter * L;
            mass[i] += mh;
            mass[j] += mh;
        }
        for (int q = a; q + 2 < b && count < cap; q++) { // bending: across two edges (the middle vertex in mid)
            uint32_t i = order[q], c1 = order[q + 1], j = order[q + 2];
            float L = fmaxf(0.5f * (v3_len(v3_sub(rest[i], rest[c1])) + v3_len(v3_sub(rest[c1], rest[j]))), 0.005f);
            out[count][0] = i;
            out[count][1] = j;
            if (stretch) stretch[count] = 0;
            if (mid) mid[count] = (int32_t)c1;
            k[count++] = ei / (L * L * L);
        }
        for (int q = a; twist > 0.0f && q + 3 < b && count < cap; q++) { // three edges: keeps the line's shape longer
            uint32_t i = order[q], j = order[q + 3];
            float L = fmaxf(v3_len(v3_sub(rest[i], rest[j])), 1e-5f);
            out[count][0] = i;
            out[count][1] = j;
            if (stretch) stretch[count] = 0;
            if (mid) mid[count] = -1;
            k[count++] = twist * ea / L;
        }
    }
    for (int i = 0; i < n; i++)
        if (mass[i] <= 0.0f) mass[i] = 1e-3f;
done:
    free(order);
    free(starts);
    return count;
}

bool rope_tube(const Mesh* in, const vec3* pos, const RopeSettings* r, Mesh* out) {
    int n = (int)in->vert_count;
    uint32_t* order = malloc(sizeof *order * (size_t)(n ? n : 1));
    int* starts = malloc(sizeof *starts * (size_t)(n + 2));
    bool ok = order && starts;
    int chains = ok ? rope_chains(in, order, starts, n) : 0;
    mesh_free(out);
    mesh_reset(out);
    int sides = r->sides;
    for (int c = 0; ok && c < chains; c++) {
        int a = starts[c], b = starts[c + 1];
        if (b - a < 2) continue;
        if (sides < 3) { // the lines themselves
            uint32_t base = out->vert_count;
            for (int q = a; q < b; q++) mesh_add_vert(out, pos[order[q]]);
            for (int q = 0; q + 1 < b - a; q++) mesh_add_loose_edge(out, base + (uint32_t)q, base + (uint32_t)q + 1);
            continue;
        }
        // parallel transport: the first normal is the rest shape's (perpendicular to its first tangent) carried by the
        // smallest rotation from the rest tangent to the current one, then rotated along. A normal made from a fixed
        // world axis each frame jumped when the first segment crossed it (the tube spun from one frame to the next).
        vec3 t0 = v3_norm(v3_sub(pos[order[a + 1]], pos[order[a]]));
        vec3 r0 = v3_norm(v3_sub(in->co[order[a + 1]], in->co[order[a]]));
        if (!(v3_dot(r0, r0) > 0.5f)) r0 = t0;
        vec3 ref = fabsf(r0.z) < 0.9f ? v3(0, 0, 1) : v3(1, 0, 0);
        vec3 nor = v3_norm(v3_cross(r0, ref));
        {
            vec3 ax = v3_cross(r0, t0);
            float sn = v3_len(ax), cs = v3_dot(r0, t0);
            if (sn > 1e-7f) {
                ax = v3_scale(ax, 1.0f / sn);
                float ang = atan2f(sn, cs);
                vec3 kxn = v3_cross(ax, nor);
                nor = v3_add(v3_add(v3_scale(nor, cosf(ang)), v3_scale(kxn, sinf(ang))), v3_scale(ax, v3_dot(ax, nor) * (1.0f - cosf(ang))));
            } else if (cs < 0.0f) { // turned around exactly: any half turn keeps it perpendicular
                nor = v3_scale(nor, -1.0f);
            }
            nor = v3_norm(v3_sub(nor, v3_scale(t0, v3_dot(nor, t0))));
        }
        vec3 tprev = t0;
        uint32_t base = out->vert_count;
        float arc = 0.0f;
        for (int q = a; q < b; q++) {
            vec3 p = pos[order[q]];
            vec3 t = q + 1 < b ? v3_sub(pos[order[q + 1]], p) : v3_sub(p, pos[order[q - 1]]);
            if (q > a && q + 1 < b) t = v3_sub(pos[order[q + 1]], pos[order[q - 1]]);
            float tl = v3_len(t);
            t = tl > 1e-9f ? v3_scale(t, 1.0f / tl) : tprev;
            vec3 ax = v3_cross(tprev, t);
            float s = v3_len(ax), co = v3_dot(tprev, t);
            if (s > 1e-7f) { // rotate the normal by the turn of the tangent (Rodrigues)
                ax = v3_scale(ax, 1.0f / s);
                float ang = atan2f(s, co);
                vec3 kxn = v3_cross(ax, nor);
                nor = v3_add(v3_add(v3_scale(nor, cosf(ang)), v3_scale(kxn, sinf(ang))), v3_scale(ax, v3_dot(ax, nor) * (1.0f - cosf(ang))));
            }
            nor = v3_norm(v3_sub(nor, v3_scale(t, v3_dot(nor, t))));
            vec3 bin = v3_cross(t, nor);
            tprev = t;
            if (q > a) arc += v3_len(v3_sub(p, pos[order[q - 1]]));
            for (int k = 0; k < sides; k++) {
                float ang = 6.2831853f * (float)k / (float)sides;
                vec3 d = v3_add(v3_scale(nor, cosf(ang) * r->radius), v3_scale(bin, sinf(ang) * r->radius));
                mesh_add_vert(out, v3_add(p, d));
            }
            (void)arc;
        }
        int rings = b - a;
        for (int q = 0; q + 1 < rings; q++)
            for (int k = 0; k < sides; k++) {
                uint32_t i0 = base + (uint32_t)(q * sides + k), i1 = base + (uint32_t)(q * sides + (k + 1) % sides);
                uint32_t f[4] = { i0, i1, i1 + (uint32_t)sides, i0 + (uint32_t)sides };
                mesh_add_face(out, f, 4);
            }
    }
    free(order);
    free(starts);
    if (!ok) return false;
    mesh_set_smooth(out, true);
    mesh_rebuild(out);
    return true;
}

int rope_resample(const vec3* pts, int count, float step, vec3* out, int cap) {
    if (count < 2 || cap < 2 || !(step > 0.0f)) return 0;
    double total = 0.0;
    for (int k = 0; k + 1 < count; k++) total += v3_len(v3_sub(pts[k + 1], pts[k]));
    if (total < 1e-9) return 0;
    int segs = (int)floor(total / step + 0.5);
    if (segs < 1) segs = 1;
    if (segs > cap - 1) segs = cap - 1;
    double each = total / segs, at = 0.0; // arc length where the current input segment starts
    int k = 0, n = 0;
    out[n++] = pts[0];
    for (int q = 1; q < segs; q++) {
        double want = each * q;
        float len = v3_len(v3_sub(pts[k + 1], pts[k]));
        while (k + 2 < count && at + len < want) {
            at += len;
            k++;
            len = v3_len(v3_sub(pts[k + 1], pts[k]));
        }
        float t = len > 1e-12f ? (float)((want - at) / len) : 0.0f;
        out[n++] = v3_add(pts[k], v3_scale(v3_sub(pts[k + 1], pts[k]), fminf(fmaxf(t, 0.0f), 1.0f)));
    }
    out[n++] = pts[count - 1];
    return n;
}

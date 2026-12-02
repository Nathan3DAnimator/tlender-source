// Crowds: triangles and rays (crowd_internal.h) — the ground, the walls and the navmesh read the scene's meshes through
// a small BVH of world triangles (median splits on the longest axis).
#include "crowd_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "mesh.h"
#include "scene.h"

void crowd_bvh_free(CrowdBvh* b) {
    free(b->tri);
    free(b->order);
    free(b->nodes);
    memset(b, 0, sizeof *b);
}

static bool tri_push(CrowdBvh* b, vec3 p0, vec3 p1, vec3 p2) {
    if (b->ntri == b->cap) {
        int nc = b->cap ? b->cap * 2 : 1024;
        float* t = realloc(b->tri, sizeof(float) * 9 * (size_t)nc);
        if (!t) return false;
        b->tri = t;
        b->cap = nc;
    }
    float* t = b->tri + (size_t)b->ntri * 9;
    t[0] = p0.x, t[1] = p0.y, t[2] = p0.z, t[3] = p1.x, t[4] = p1.y, t[5] = p1.z, t[6] = p2.x, t[7] = p2.y, t[8] = p2.z;
    b->ntri++;
    return true;
}

void crowd_bvh_add_object(const Scene* s, int object, CrowdBvh* b) {
    if (object < 0 || object >= s->object_count) return;
    const Object* o = &s->objects[object];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || !m->face_count) return;
    mat4 W = object_matrix(o);
    uint32_t small[3 * 62];
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t fs = m->face_start[f], n = m->face_size[f];
        if (n < 3) continue;
        uint32_t* tris = n <= 64 ? small : malloc(sizeof *tris * 3 * (n - 2));
        if (!tris) continue;
        mesh_face_triangles(m, f, fs, tris);
        for (uint32_t k = 0; k + 2 < n; k++)
            tri_push(b, mat4_mul_point(W, m->co[m->loops[tris[3 * k]]]), mat4_mul_point(W, m->co[m->loops[tris[3 * k + 1]]]),
                     mat4_mul_point(W, m->co[m->loops[tris[3 * k + 2]]]));
        if (tris != small) free(tris);
    }
}

static int g_axis;
static const float* g_cent;
static int cmp_cent(const void* a, const void* b) {
    float x = g_cent[*(const int*)a * 3 + g_axis], y = g_cent[*(const int*)b * 3 + g_axis];
    return x < y ? -1 : x > y;
}

static void node_bounds(CrowdBvh* b, CrowdBNode* n) {
    for (int k = 0; k < 3; k++) n->lo[k] = 1e30f, n->hi[k] = -1e30f;
    for (int i = n->first; i < n->first + n->count; i++) {
        const float* t = b->tri + (size_t)b->order[i] * 9;
        for (int v = 0; v < 3; v++)
            for (int k = 0; k < 3; k++) {
                n->lo[k] = fminf(n->lo[k], t[v * 3 + k]);
                n->hi[k] = fmaxf(n->hi[k], t[v * 3 + k]);
            }
    }
}

bool crowd_bvh_build(CrowdBvh* b) {
    if (!b->ntri) return true;
    b->order = malloc(sizeof *b->order * (size_t)b->ntri);
    b->nodes = malloc(sizeof *b->nodes * (size_t)(2 * b->ntri + 1));
    float* cent = malloc(sizeof(float) * 3 * (size_t)b->ntri);
    int* stack = malloc(sizeof(int) * 128);
    if (!b->order || !b->nodes || !cent || !stack) {
        free(cent);
        free(stack);
        return false;
    }
    for (int i = 0; i < b->ntri; i++) {
        b->order[i] = i;
        const float* t = b->tri + (size_t)i * 9;
        for (int k = 0; k < 3; k++) cent[i * 3 + k] = (t[k] + t[3 + k] + t[6 + k]) / 3.0f;
    }
    b->nnodes = 1;
    b->nodes[0].first = 0;
    b->nodes[0].count = b->ntri;
    int sp = 0;
    stack[sp++] = 0;
    g_cent = cent;
    while (sp > 0) {
        int ni = stack[--sp];
        CrowdBNode* n = &b->nodes[ni];
        node_bounds(b, n);
        if (n->count <= 4 || sp >= 120) continue;
        float ext[3] = { n->hi[0] - n->lo[0], n->hi[1] - n->lo[1], n->hi[2] - n->lo[2] };
        g_axis = ext[1] > ext[0] ? (ext[2] > ext[1] ? 2 : 1) : (ext[2] > ext[0] ? 2 : 0);
        qsort(b->order + n->first, (size_t)n->count, sizeof(int), cmp_cent);
        int half = n->count / 2, first = n->first, count = n->count;
        int l = b->nnodes, r = b->nnodes + 1;
        b->nnodes += 2;
        b->nodes[l].first = first;
        b->nodes[l].count = half;
        b->nodes[r].first = first + half;
        b->nodes[r].count = count - half;
        n = &b->nodes[ni];
        n->first = l;
        n->count = 0;
        stack[sp++] = l;
        stack[sp++] = r;
    }
    free(cent);
    free(stack);
    memcpy(b->lo, b->nodes[0].lo, sizeof b->lo);
    memcpy(b->hi, b->nodes[0].hi, sizeof b->hi);
    return true;
}

static bool box_hit(const CrowdBNode* n, vec3 o, vec3 inv, float tmax) {
    float t0 = 0.0f, t1 = tmax;
    const float oo[3] = { o.x, o.y, o.z }, ii[3] = { inv.x, inv.y, inv.z };
    for (int k = 0; k < 3; k++) {
        float a = (n->lo[k] - oo[k]) * ii[k], c = (n->hi[k] - oo[k]) * ii[k];
        if (a > c) {
            float tmp = a;
            a = c;
            c = tmp;
        }
        t0 = a > t0 ? a : t0;
        t1 = c < t1 ? c : t1;
        if (t0 > t1) return false;
    }
    return true;
}

float crowd_bvh_ray(const CrowdBvh* b, vec3 o, vec3 d, float tmax, vec3* nrm) {
    if (!b->nnodes) return tmax;
    vec3 inv = v3(fabsf(d.x) > 1e-12f ? 1.0f / d.x : 1e30f, fabsf(d.y) > 1e-12f ? 1.0f / d.y : 1e30f,
                  fabsf(d.z) > 1e-12f ? 1.0f / d.z : 1e30f);
    int stack[64], sp = 0;
    stack[sp++] = 0;
    float best = tmax;
    while (sp > 0) {
        const CrowdBNode* n = &b->nodes[stack[--sp]];
        if (!box_hit(n, o, inv, best)) continue;
        if (n->count == 0) {
            if (sp < 62) {
                stack[sp++] = n->first;
                stack[sp++] = n->first + 1;
            }
            continue;
        }
        for (int i = n->first; i < n->first + n->count; i++) {
            const float* t = b->tri + (size_t)b->order[i] * 9;
            vec3 a = v3(t[0], t[1], t[2]), e1 = v3(t[3] - t[0], t[4] - t[1], t[5] - t[2]), e2 = v3(t[6] - t[0], t[7] - t[1], t[8] - t[2]);
            vec3 pv = v3_cross(d, e2);
            float det = v3_dot(e1, pv);
            if (fabsf(det) < 1e-12f) continue;
            float id = 1.0f / det;
            vec3 tv = v3_sub(o, a);
            float u = v3_dot(tv, pv) * id;
            if (u < 0.0f || u > 1.0f) continue;
            vec3 qv = v3_cross(tv, e1);
            float v = v3_dot(d, qv) * id;
            if (v < 0.0f || u + v > 1.0f) continue;
            float h = v3_dot(e2, qv) * id;
            if (h > 1e-5f && h < best) {
                best = h;
                if (nrm) *nrm = v3_norm(v3_cross(e1, e2));
            }
        }
    }
    return best;
}

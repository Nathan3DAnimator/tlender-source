// Blender's hair node groups, curve by curve (hair_bnodes.h). The steps follow the groups' graphs (procedural hair
// node assets of 4.0-5.3) and the float math of the built-in nodes they use.
#include "hair_bnodes.h"

#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "hair.h"
#include "hair_psys.h"
#include "mesh_attr.h"
#include "hair_psys_tables.inc"
#include "hair_psys_util.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// ---------------------------------------------------------------------------------------------------------------------
// Small math (Blender's operation order)
// ---------------------------------------------------------------------------------------------------------------------

static inline void v_sub(float r[3], const float a[3], const float b[3]) { r[0] = a[0] - b[0], r[1] = a[1] - b[1], r[2] = a[2] - b[2]; }
static inline void v_cross(float r[3], const float a[3], const float b[3]) {
    r[0] = a[1] * b[2] - a[2] * b[1];
    r[1] = a[2] * b[0] - a[0] * b[2];
    r[2] = a[0] * b[1] - a[1] * b[0];
}
static inline float v_dot(const float a[3], const float b[3]) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
static inline float v_len(const float a[3]) { return sqrtf(v_dot(a, a)); }
static float v_norm(float v[3]) {
    float d = v_dot(v, v);
    if (d > 1.0e-35f) {
        d = sqrtf(d);
        float inv = 1.0f / d;
        v[0] *= inv, v[1] *= inv, v[2] *= inv;
        return d;
    }
    v[0] = v[1] = v[2] = 0.0f;
    return 0.0f;
}
static void normal_tri(float n[3], const float a[3], const float b[3], const float c[3]) { // normal_tri_v3
    float n1[3], n2[3];
    v_sub(n1, a, b);
    v_sub(n2, b, c);
    v_cross(n, n1, n2);
    v_norm(n);
}
static float area_tri(const float a[3], const float b[3], const float c[3]) { // area_tri_v3
    float n1[3], n2[3], n[3];
    v_sub(n1, a, b);
    v_sub(n2, b, c);
    v_cross(n, n1, n2);
    return v_len(n) * 0.5f;
}

// Bob Jenkins' lookup3 (BLI_hash / noise::hash)
#define ROT(x, k) (((x) << (k)) | ((x) >> (32 - (k))))
#define FINAL(a, b, c)                                                                                                  \
    {                                                                                                                   \
        c ^= b; c -= ROT(b, 14); a ^= c; a -= ROT(c, 11); b ^= a; b -= ROT(a, 25);                                      \
        c ^= b; c -= ROT(b, 16); a ^= c; a -= ROT(c, 4);  b ^= a; b -= ROT(a, 14);                                      \
        c ^= b; c -= ROT(b, 24);                                                                                        \
    }
static uint32_t hash2(uint32_t kx, uint32_t ky) {
    uint32_t a, b, c;
    a = b = c = 0xdeadbeefu + (2u << 2) + 13u;
    b += ky;
    a += kx;
    FINAL(a, b, c);
    return c;
}
static uint32_t hash3(uint32_t kx, uint32_t ky, uint32_t kz) {
    uint32_t a, b, c;
    a = b = c = 0xdeadbeefu + (3u << 2) + 13u;
    c += kz;
    b += ky;
    a += kx;
    FINAL(a, b, c);
    return c;
}
static inline uint32_t fbits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}
static float hash_float3_to_float(const float v[3]) {
    return (float)hash3(fbits(v[0]), fbits(v[1]), fbits(v[2])) / (float)0xFFFFFFFFu;
}

// rotation_between_vecs_to_mat3 (m[column][row])
static void rotation_between(float m[3][3], const float v1[3], const float v2[3]) {
    float axis[3];
    v_cross(axis, v1, v2);
    float s = v_norm(axis), c = v_dot(v1, v2);
    if (!(s > FLT_EPSILON)) {
        if (c > 0.0f) {
            memset(m, 0, sizeof(float) * 9);
            m[0][0] = m[1][1] = m[2][2] = 1.0f;
            return;
        }
        // ortho_v3_v3: a vector perpendicular to v1
        int ax = fabsf(v1[0]) < fabsf(v1[1]) ? (fabsf(v1[0]) < fabsf(v1[2]) ? 0 : 2) : (fabsf(v1[1]) < fabsf(v1[2]) ? 1 : 2);
        (void)ax;
        float a0 = fabsf(v1[0]), a1 = fabsf(v1[1]), a2 = fabsf(v1[2]);
        int axis_dom = a0 > a1 ? (a0 > a2 ? 0 : 2) : (a1 > a2 ? 1 : 2);
        if (axis_dom == 0) axis[0] = -v1[1] - v1[2], axis[1] = v1[0], axis[2] = v1[0];
        else if (axis_dom == 1) axis[0] = v1[1], axis[1] = -v1[0] - v1[2], axis[2] = v1[1];
        else axis[0] = v1[2], axis[1] = v1[2], axis[2] = -v1[0] - v1[1];
        v_norm(axis);
        s = 0.0f, c = -1.0f;
    }
    float ico = 1.0f - c, nsi[3] = { axis[0] * s, axis[1] * s, axis[2] * s };
    float n00 = axis[0] * axis[0] * ico, n01 = axis[0] * axis[1] * ico, n11 = axis[1] * axis[1] * ico;
    float n02 = axis[0] * axis[2] * ico, n12 = axis[1] * axis[2] * ico, n22 = axis[2] * axis[2] * ico;
    m[0][0] = n00 + c, m[0][1] = n01 + nsi[2], m[0][2] = n02 - nsi[1];
    m[1][0] = n01 - nsi[2], m[1][1] = n11 + c, m[1][2] = n12 + nsi[0];
    m[2][0] = n02 + nsi[1], m[2][1] = n12 - nsi[0], m[2][2] = n22 + c;
}
static void m3_mul(float r[3], const float m[3][3], const float v[3]) {
    r[0] = m[0][0] * v[0] + m[1][0] * v[1] + m[2][0] * v[2];
    r[1] = m[0][1] * v[0] + m[1][1] * v[1] + m[2][1] * v[2];
    r[2] = m[0][2] * v[0] + m[1][2] * v[1] + m[2][2] * v[2];
}

// ---------------------------------------------------------------------------------------------------------------------
// Data
// ---------------------------------------------------------------------------------------------------------------------

HairBNodes* hair_bnodes_new(void) {
    HairBNodes* b = calloc(1, sizeof *b);
    if (!b) return NULL;
    b->density = 10.0f;
    b->density_mask = 1.0f;
    b->viewport_amount = 1.0f;
    b->guides_k = 4;
    b->part_islands = true;
    b->hair_length = 1.0f;
    b->control_points = 12;
    for (int k = 0; k < 16; k++) b->to_surface[k] = (k % 5) == 0 ? 1.0f : 0.0f;
    return b;
}
HairBNodes* hair_bnodes_copy(const HairBNodes* b) {
    if (!b) return NULL;
    HairBNodes* r = malloc(sizeof *r);
    if (r) *r = *b;
    return r;
}
void hair_bnodes_free(HairBNodes* b) { free(b); }

void hair_bnodes_write_text(FILE* f, const HairBNodes* b) {
    if (!b) return;
    fprintf(f, "hbnodes 1 %d %d %.9g %.9g %.9g %d %d %d %d %.9g %.9g %d %u %d", b->kind, b->poisson ? 1 : 0, b->density,
            b->density_mask, b->viewport_amount, b->seed, b->guides_k, b->part_islands ? 1 : 0, b->follow_normal ? 1 : 0,
            b->distance_to_guides, b->hair_length, b->control_points, b->guide_count, b->surface_relative ? 1 : 0);
    for (int k = 0; k < 16; k++) fprintf(f, " %.9g", b->to_surface[k]);
    fprintf(f, " %s\n", b->mask_attr[0] ? b->mask_attr : "-");
}

HairBNodes* hair_bnodes_read_text(const char* line) {
    HairBNodes* b = hair_bnodes_new();
    if (!b) return NULL;
    int ver, kind, po, pi, fn, rel, used = 0;
    unsigned gc;
    if (sscanf(line, "hbnodes %d %d %d %f %f %f %d %d %d %d %f %f %d %u %d%n", &ver, &kind, &po, &b->density, &b->density_mask,
               &b->viewport_amount, &b->seed, &b->guides_k, &pi, &fn, &b->distance_to_guides, &b->hair_length,
               &b->control_points, &gc, &rel, &used) != 15) {
        free(b);
        return NULL;
    }
    b->kind = kind, b->poisson = po != 0, b->part_islands = pi != 0, b->follow_normal = fn != 0, b->guide_count = gc;
    b->surface_relative = rel != 0;
    const char* s = line + used;
    for (int k = 0; k < 16; k++, s += used)
        if (sscanf(s, " %f%n", &b->to_surface[k], &used) != 1) {
            free(b);
            return NULL;
        }
    char name[64] = "";
    if (sscanf(s, " %63s", name) == 1 && strcmp(name, "-") != 0) snprintf(b->mask_attr, sizeof b->mask_attr, "%s", name);
    return b;
}

// ---------------------------------------------------------------------------------------------------------------------
// The surface: Blender's corner triangles, islands, densities
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Surf {
    const Mesh* m;
    bool relative;       // positions moved by rel (the surface in the hair object's space)
    mat4 rel;
    uint32_t tri_count;
    uint32_t (*tri)[3];  // corner (loop) indices
    uint32_t* tri_face;
    int* island;         // per vertex
    float* mask;         // per vertex density mask (NULL: the constant)
    float (*vnrm)[3];    // Blender's vertex normals (corner angle weighted)
    bool ngon;
} Surf;

static void sco(const Surf* s, uint32_t loop, float out[3]) {
    vec3 c = s->m->co[s->m->loops[loop]];
    if (s->relative) c = mat4_mul_point(s->rel, c);
    out[0] = c.x, out[1] = c.y, out[2] = c.z;
}

static int uf_find(int* p, int x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

static void surf_normals(Surf* s) {
    const Mesh* m = s->m;
    // vertex normals: the faces' normals weighted by the corner angles
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t k = m->face_size[f], a = m->face_start[f];
        if (k < 3) continue;
        float fn[3] = { 0, 0, 0 }; // Newell
        for (uint32_t q = 0; q < k; q++) {
            float p[3], nx[3];
            sco(s, a + q, p), sco(s, a + (q + 1) % k, nx);
            fn[0] += (p[1] - nx[1]) * (p[2] + nx[2]);
            fn[1] += (p[2] - nx[2]) * (p[0] + nx[0]);
            fn[2] += (p[0] - nx[0]) * (p[1] + nx[1]);
        }
        v_norm(fn);
        for (uint32_t q = 0; q < k; q++) {
            float p[3], pr[3], nx[3], e1[3], e2[3];
            sco(s, a + q, p), sco(s, a + (q + k - 1) % k, pr), sco(s, a + (q + 1) % k, nx);
            v_sub(e1, pr, p), v_sub(e2, nx, p);
            v_norm(e1), v_norm(e2);
            float d = v_dot(e1, e2), ang = d <= -1.0f ? (float)M_PI : (d >= 1.0f ? 0.0f : acosf(d));
            float* vn = s->vnrm[m->loops[a + q]];
            vn[0] += fn[0] * ang, vn[1] += fn[1] * ang, vn[2] += fn[2] * ang;
        }
    }
    for (uint32_t v = 0; v < m->vert_count; v++) v_norm(s->vnrm[v]);
}

static bool surf_make(Surf* s, const Mesh* m, const char* mask_attr) {
    memset(s, 0, sizeof *s);
    s->m = m;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) n += m->face_size[f] >= 3 ? m->face_size[f] - 2 : 0;
    s->tri = malloc(sizeof *s->tri * (n + 1));
    s->tri_face = malloc(sizeof *s->tri_face * (n + 1));
    s->island = malloc(sizeof *s->island * (m->vert_count + 1));
    s->vnrm = calloc((size_t)m->vert_count + 1, sizeof *s->vnrm);
    if (!s->tri || !s->tri_face || !s->island || !s->vnrm) return false;
    uint32_t t = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t k = m->face_size[f], a = m->face_start[f];
        if (k < 3) continue;
        if (k == 4) {
            float v0[3], v1[3], v2[3], v3[3], d12[3], d13[3], d14[3], ca[3], cb[3];
            sco(s, a, v0), sco(s, a + 1, v1), sco(s, a + 2, v2), sco(s, a + 3, v3);
            v_sub(d12, v1, v0), v_sub(d13, v2, v0), v_sub(d14, v3, v0);
            v_cross(ca, d12, d13), v_cross(cb, d14, d13);
            bool flip = v_dot(ca, cb) > 0.0f; // is_quad_flip_v3_first_third_fast
            if (flip) {
                s->tri[t][0] = a, s->tri[t][1] = a + 1, s->tri[t][2] = a + 3, s->tri_face[t++] = f;
                s->tri[t][0] = a + 1, s->tri[t][1] = a + 2, s->tri[t][2] = a + 3, s->tri_face[t++] = f;
            } else {
                s->tri[t][0] = a, s->tri[t][1] = a + 1, s->tri[t][2] = a + 2, s->tri_face[t++] = f;
                s->tri[t][0] = a, s->tri[t][1] = a + 2, s->tri[t][2] = a + 3, s->tri_face[t++] = f;
            }
        } else {
            if (k > 4) s->ngon = true; // Blender's polyfill: fanned here
            for (uint32_t q = 1; q + 1 < k; q++) s->tri[t][0] = a, s->tri[t][1] = a + q, s->tri[t][2] = a + q + 1, s->tri_face[t++] = f;
        }
    }
    s->tri_count = t;
    // islands: the vertices joined by the faces' edges and the loose edges
    for (uint32_t v = 0; v < m->vert_count; v++) s->island[v] = (int)v;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t q = 0; q < m->face_size[f]; q++) {
            int x = uf_find(s->island, (int)m->loops[m->face_start[f] + q]);
            int y = uf_find(s->island, (int)m->loops[m->face_start[f] + (q + 1) % m->face_size[f]]);
            if (x != y) s->island[x > y ? x : y] = x > y ? y : x;
        }
    for (uint32_t e = 0; e < m->loose_count; e++) {
        int x = uf_find(s->island, (int)m->loose[e][0]), y = uf_find(s->island, (int)m->loose[e][1]);
        if (x != y) s->island[x > y ? x : y] = x > y ? y : x;
    }
    for (uint32_t v = 0; v < m->vert_count; v++) s->island[v] = uf_find(s->island, (int)v);
    surf_normals(s);
    if (mask_attr && mask_attr[0]) {
        s->mask = malloc(sizeof *s->mask * (m->vert_count + 1));
        if (!s->mask) return false;
        const MeshAttr* at = mesh_attr_find(m, mask_attr);
        bool found = false;
        if (at && at->domain == 0 && at->comps >= 1 && at->count >= m->vert_count) {
            for (uint32_t v = 0; v < m->vert_count; v++) s->mask[v] = at->data[(size_t)v * at->comps];
            found = true;
        }
        for (int g = 0; g < m->vgroup_count && !found; g++)
            if (strcmp(m->vgroups[g].name, mask_attr) == 0) {
                for (uint32_t v = 0; v < m->vert_count; v++) s->mask[v] = m->vgroups[g].w ? m->vgroups[g].w[v] : 0.0f;
                found = true;
            }
        if (!found)
            for (uint32_t v = 0; v < m->vert_count; v++) s->mask[v] = 0.0f; // Blender reads a missing attribute as 0
    }
    return true;
}

static void surf_free(Surf* s) {
    free(s->tri), free(s->tri_face), free(s->island), free(s->mask), free(s->vnrm);
}

// ---------------------------------------------------------------------------------------------------------------------
// Distribute Points on Faces
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Pts {
    float (*co)[3];
    float (*bary)[3];
    uint32_t* tri;
    uint32_t count, cap;
} Pts;

static bool pts_push(Pts* p, const float co[3], const float b[3], uint32_t tri) {
    if (p->count == p->cap) {
        uint32_t cap = p->cap ? p->cap * 2 : 1024;
        void* a = realloc(p->co, sizeof *p->co * cap);
        if (!a) return false;
        p->co = a;
        a = realloc(p->bary, sizeof *p->bary * cap);
        if (!a) return false;
        p->bary = a;
        a = realloc(p->tri, sizeof *p->tri * cap);
        if (!a) return false;
        p->tri = a;
        p->cap = cap;
    }
    memcpy(p->co[p->count], co, 12);
    memcpy(p->bary[p->count], b, 12);
    p->tri[p->count++] = tri;
    return true;
}
static void pts_free(Pts* p) { free(p->co), free(p->bary), free(p->tri); }

// sample_mesh_surface; density: per corner (NULL: base alone)
static bool sample_surface(const Surf* s, float base, const float* corner_density, int seed, Pts* out) {
    for (uint32_t t = 0; t < s->tri_count; t++) {
        float v0[3], v1[3], v2[3];
        sco(s, s->tri[t][0], v0), sco(s, s->tri[t][1], v1), sco(s, s->tri[t][2], v2);
        float fac = 1.0f;
        if (corner_density) {
            float d0 = fmaxf(0.0f, corner_density[s->tri[t][0]]), d1 = fmaxf(0.0f, corner_density[s->tri[t][1]]),
                  d2 = fmaxf(0.0f, corner_density[s->tri[t][2]]);
            fac = (d0 + d1 + d2) / 3.0f;
        }
        float area = area_tri(v0, v1, v2);
        BRng r;
        rng_seed(&r, hash2(t, (uint32_t)seed * 5383843u)); // the node's seed x 5383843 (measured)
        float amount = area * base * fac;
        float prob = amount - floorf(amount);
        bool add = prob > rng_float(&r);
        int n = (int)amount + (add ? 1 : 0);
        for (int i = 0; i < n; i++) {
            float r1 = rng_float(&r), r2 = rng_float(&r);
            if (r1 + r2 > 1.0f) r1 = 1.0f - r1, r2 = 1.0f - r2;
            float b[3] = { r1, r2, 1.0f - r1 - r2 }, p[3];
            for (int k = 0; k < 3; k++) p[k] = v0[k] * b[0] + v1[k] * b[1] + v2[k] * b[2];
            if (!pts_push(out, p, b, t)) return false;
        }
    }
    return true;
}

// Poisson elimination by the minimum distance (a grid instead of Blender's kd-tree: the same points)
static void eliminate_close(const Pts* p, float dmin, bool* elim) {
    if (dmin <= 0.0f || !p->count) return;
    float lo[3] = { INFINITY, INFINITY, INFINITY };
    for (uint32_t i = 0; i < p->count; i++)
        for (int k = 0; k < 3; k++) lo[k] = fminf(lo[k], p->co[i][k]);
    uint32_t hsize = 1;
    while (hsize < p->count * 2) hsize <<= 1;
    int32_t* head = malloc(sizeof *head * hsize);
    int32_t* next = malloc(sizeof *next * p->count);
    if (!head || !next) {
        free(head), free(next);
        return;
    }
    for (uint32_t i = 0; i < hsize; i++) head[i] = -1;
    float inv = 1.0f / dmin;
#define CELL(x, y, z) ((uint32_t)(((uint32_t)(x) * 73856093u) ^ ((uint32_t)(y) * 19349663u) ^ ((uint32_t)(z) * 83492791u)) & (hsize - 1))
    for (uint32_t i = 0; i < p->count; i++) {
        int cx = (int)((p->co[i][0] - lo[0]) * inv), cy = (int)((p->co[i][1] - lo[1]) * inv), cz = (int)((p->co[i][2] - lo[2]) * inv);
        uint32_t h = CELL(cx, cy, cz);
        next[i] = head[h];
        head[h] = (int32_t)i;
    }
    float r2 = dmin * dmin;
    for (uint32_t i = 0; i < p->count; i++) {
        if (elim[i]) continue;
        int cx = (int)((p->co[i][0] - lo[0]) * inv), cy = (int)((p->co[i][1] - lo[1]) * inv), cz = (int)((p->co[i][2] - lo[2]) * inv);
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dz = -1; dz <= 1; dz++)
                    for (int32_t j = head[CELL(cx + dx, cy + dy, cz + dz)]; j >= 0; j = next[j])
                        if ((uint32_t)j != i && kd_dist2(p->co[i], p->co[j]) <= r2) elim[j] = true;
    }
#undef CELL
    free(head), free(next);
}

// The distributed points with their triangle normals (the group's distribution: Random or Poisson Disk)
static bool distribute(const HairBNodes* b, const Surf* s, bool render, Pts* out) {
    const Mesh* m = s->m;
    float amount = render ? 1.0f : fminf(1.0f, fmaxf(0.0f, b->viewport_amount));
    float* mask_c = NULL; // the Density Mask per corner
    if (s->mask) {
        mask_c = malloc(sizeof *mask_c * (m->loop_count + 1));
        if (!mask_c) return false;
        for (uint32_t l = 0; l < m->loop_count; l++) mask_c[l] = s->mask[m->loops[l]];
    }
    bool ok;
    if (!b->poisson) {
        float* dens = malloc(sizeof *dens * (m->loop_count + 1));
        if (!dens) {
            free(mask_c);
            return false;
        }
        for (uint32_t l = 0; l < m->loop_count; l++) {
            float mask = mask_c ? mask_c[l] : b->density_mask;
            dens[l] = b->density * (amount * mask); // Math.009 = Density x (Switch x Density Mask)
        }
        ok = sample_surface(s, 1.0f, dens, b->seed, out);
        free(dens);
    } else {
        float dmin = sqrtf(0.3f / b->density), dmax = b->density * 2.0f * amount;
        Pts all = { 0 };
        ok = sample_surface(s, dmax, NULL, b->seed, &all);
        bool* elim = ok ? calloc((size_t)all.count + 1, 1) : NULL;
        if (ok && elim) {
            eliminate_close(&all, dmin, elim);
            for (uint32_t i = 0; i < all.count; i++) { // the density factors
                if (elim[i]) continue;
                const uint32_t* t = s->tri[all.tri[i]];
                float f0 = fmaxf(0.0f, mask_c ? mask_c[t[0]] : b->density_mask), f1 = fmaxf(0.0f, mask_c ? mask_c[t[1]] : b->density_mask),
                      f2 = fmaxf(0.0f, mask_c ? mask_c[t[2]] : b->density_mask);
                float prob = f0 * all.bary[i][0] + f1 * all.bary[i][1] + f2 * all.bary[i][2];
                if (hash_float3_to_float(all.bary[i]) > prob) elim[i] = true;
            }
            // eliminate_points_based_on_mask: from the end, each eliminated point swapped with the last (remove_and_reorder)
            uint32_t cnt = all.count;
            for (int64_t i = (int64_t)all.count - 1; i >= 0; i--) {
                if (!elim[i]) continue;
                cnt--;
                if ((uint32_t)i != cnt) {
                    memcpy(all.co[i], all.co[cnt], 12);
                    memcpy(all.bary[i], all.bary[cnt], 12);
                    all.tri[i] = all.tri[cnt];
                }
            }
            for (uint32_t i = 0; i < cnt && ok; i++) ok = pts_push(out, all.co[i], all.bary[i], all.tri[i]);
        } else {
            ok = false;
        }
        free(elim);
        pts_free(&all);
    }
    free(mask_c);
    return ok;
}

// ---------------------------------------------------------------------------------------------------------------------
// Interpolate Curves
// ---------------------------------------------------------------------------------------------------------------------

typedef struct Guides {
    uint32_t count;
    const uint32_t* start;
    float (*p)[3];      // hair object space
    float* lengths;     // per guide point - 1: accumulated (lengths[start[c] - c + i])
    float (*up)[3];
    int* group;
} Guides;

typedef struct Curves { // the output
    uint32_t count, pt_count, cap, pt_cap;
    uint32_t* start;
    float (*p)[3];
    uint32_t* root_tri;   // Blender corner triangle of the root, UINT32_MAX: a guide copy (root_guide)
    float (*root_bary)[3];
    uint32_t* root_guide;
} Curves;

static bool curves_add(Curves* c, uint32_t n) {
    if (c->count + 1 >= c->cap) {
        uint32_t cap = c->cap ? c->cap * 2 : 1024;
        void* a = realloc(c->start, sizeof *c->start * (cap + 1));
        if (!a) return false;
        c->start = a;
        a = realloc(c->root_tri, sizeof *c->root_tri * cap);
        if (!a) return false;
        c->root_tri = a;
        a = realloc(c->root_bary, sizeof *c->root_bary * cap);
        if (!a) return false;
        c->root_bary = a;
        a = realloc(c->root_guide, sizeof *c->root_guide * cap);
        if (!a) return false;
        c->root_guide = a;
        c->cap = cap;
    }
    if (c->pt_count + n > c->pt_cap) {
        uint32_t cap = c->pt_cap ? c->pt_cap : 4096;
        while (cap < c->pt_count + n) cap *= 2;
        void* a = realloc(c->p, sizeof *c->p * cap);
        if (!a) return false;
        c->p = a;
        c->pt_cap = cap;
    }
    if (c->count == 0) c->start[0] = 0;
    c->start[c->count + 1] = c->start[c->count] + n;
    c->pt_count += n;
    c->count++;
    return true;
}

// One child curve from its point (position, up, group) and the guides of the group's kd-tree
static bool interpolate_one(const Guides* g, const KdTree* kd, int kd_guides, const float pos[3], const float up[3], int k,
                            Curves* out) {
    int idx[64];
    float w[64];
    int count = 0;
    if (k > 63) k = 63;
    bool extra = kd_guides > k;
    int find = k + (extra ? 1 : 0);
    KdNear near[64];
    int found = kd ? kd_nearest(kd, pos, near, find) : 0;
    if (found == 0) return true; // no guides in the group: no curve points (Blender makes an empty curve)
    float maxd = 0.0f;
    for (int i = 0; i < found; i++) maxd = fmaxf(maxd, near[i].dist);
    if (maxd == 0.0f) {
        idx[0] = near[0].index, w[0] = 1.0f, count = 1;
    } else {
        float tot = 0.0f;
        int lim = found < k ? found : k;
        for (int i = 0; i < lim; i++) {
            // (dmax - d) / d with the extra neighbor (dmax its distance: zero at it); without it (the group has k guides or
            // fewer) measured: 1 / d
            float weight = extra ? (maxd - near[i].dist) / fmaxf(near[i].dist, 0.000001f) : 1.0f / fmaxf(near[i].dist, 0.000001f);
            if (weight > 0.0f) {
                tot += weight;
                idx[count] = near[i].index, w[count] = weight, count++;
            }
        }
        if (count == 0) {
            idx[0] = near[0].index, w[0] = 1.0f, count = 1;
        } else {
            for (int i = 0; i < count; i++) w[i] /= tot;
        }
    }
    float wsum = 0.0f;
    for (int i = 0; i < count; i++) wsum += w[i] * (float)(g->start[idx[i] + 1] - g->start[idx[i]]);
    int np = (int)roundf(wsum);
    if (np < 1) np = 1;
    // Measured: a child copies its guide's points only when it has that one guide alone (no extra neighbor searched);
    // otherwise (a guide copy of the group too) the guides are sampled by length
    bool direct = count == 1 && !extra && (int)(g->start[idx[0] + 1] - g->start[idx[0]]) == np;
    if (!curves_add(out, (uint32_t)np)) return false;
    float(*cp)[3] = out->p + out->start[out->count - 1];
    for (int j = 0; j < np; j++) cp[j][0] = cp[j][1] = cp[j][2] = 0.0f;
    for (int i = 0; i < count; i++) {
        uint32_t c = (uint32_t)idx[i], a = g->start[c], n = g->start[c + 1] - a;
        const float* root = g->p[a];
        bool same = g->up[c][0] == up[0] && g->up[c][1] == up[1] && g->up[c][2] == up[2];
        float rot[3][3];
        if (!same) rotation_between(rot, g->up[c], up);
        const float* lens = g->lengths + (a - c);
        float total = n > 1 ? lens[n - 2] : 0.0f;
        float step = np > 1 ? total / (float)(np - 1) : 0.0f;
        if (!(np > 1) || !isfinite(step)) step = 0.0f;
        for (int j = 0; j < np; j++) {
            float sp[3];
            if (direct) {
                memcpy(sp, g->p[a + j], 12);
            } else if (n < 2) {
                memcpy(sp, root, 12);
            } else {
                float len = (float)j * step;
                int seg;
                float fac;
                if (len >= total) {
                    seg = (int)n - 2, fac = 1.0f;
                } else {
                    int lo = 0, hi = (int)n - 1; // upper_bound over lens[0 .. n-2]
                    while (lo < hi) {
                        int mid = (lo + hi) / 2;
                        if (lens[mid] <= len) lo = mid + 1;
                        else hi = mid;
                    }
                    seg = lo;
                    float st = seg == 0 ? 0.0f : lens[seg - 1], sl = lens[seg] - st;
                    float inv = sl == 0.0f ? 0.0f : 1.0f / sl;
                    fac = (len - st) * inv;
                }
                const float *pa = g->p[a + seg], *pb = g->p[a + seg + 1];
                for (int q = 0; q < 3; q++) sp[q] = pa[q] * (1.0f - fac) + pb[q] * fac;
            }
            float rel[3];
            v_sub(rel, sp, root);
            float rr[3];
            if (!same) m3_mul(rr, rot, rel);
            else memcpy(rr, rel, 12);
            for (int q = 0; q < 3; q++) cp[j][q] += w[i] * rr[q];
        }
    }
    for (int j = 0; j < np; j++)
        for (int q = 0; q < 3; q++) cp[j][q] += pos[q];
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// The groups
// ---------------------------------------------------------------------------------------------------------------------

// Sample UV Surface (Blender's ReverseUVSampler): the corner triangle holding a UV and its weights. False when no
// triangle holds it or several do (overlapping UVs): Blender then gives the value 0.
static bool uv_lookup(const Surf* s, const float uv[2], uint32_t* tri, float w[3]) {
    const Mesh* m = s->m;
    if (!m->uv || m->no_uv) return false;
    const float edge_eps = 0.00001f;
    float best = FLT_MAX, bw[3] = { 0, 0, 0 };
    uint32_t bt = 0;
    for (uint32_t t = 0; t < s->tri_count; t++) {
        const float *a = m->uv[s->tri[t][0]], *b = m->uv[s->tri[t][1]], *c = m->uv[s->tri[t][2]];
        float det = (b[1] - c[1]) * (a[0] - c[0]) + (c[0] - b[0]) * (a[1] - c[1]);
        if (!(fabsf(det) > FLT_EPSILON)) continue;
        float w0 = ((b[1] - c[1]) * (uv[0] - c[0]) + (c[0] - b[0]) * (uv[1] - c[1])) / det;
        float w1 = ((c[1] - a[1]) * (uv[0] - c[0]) + (a[0] - c[0]) * (uv[1] - c[1])) / det;
        float w2 = 1.0f - w0 - w1;
        float dx = fmaxf(-w0, w0 - 1.0f), dy = fmaxf(-w1, w1 - 1.0f), dz = fmaxf(-w2, w2 - 1.0f);
        float dist = fmaxf(dx, fmaxf(dy, dz));
        if (dist <= 0.0f && best <= 0.0f && fmaxf(dist, best) < -edge_eps) return false; // in several triangles
        if (dist < best) best = dist, bt = t, bw[0] = w0, bw[1] = w1, bw[2] = w2;
    }
    if (!(best < edge_eps)) return false;
    *tri = bt;
    for (int k = 0; k < 3; k++) w[k] = fminf(fmaxf(bw[k], 0.0f), 1.0f);
    return true;
}

// Interpolate Curves.003 of the group: the guide nearest the root, by itself (one neighbor; up vectors 0 = the same)
static bool copy_guide(Guides* g, const KdTree* kroots, int nguides, uint32_t c, const float root[3], const float up0[3],
                       Curves* out) {
    float(*up)[3] = g->up;
    float(*zero)[3] = calloc((size_t)g->count + 1, sizeof *zero);
    if (!zero) return false;
    g->up = zero;
    (void)c;
    bool ok = interpolate_one(g, kroots, nguides, root, up0, 1, out);
    g->up = up;
    free(zero);
    return ok;
}

static int nearest_index(const KdTree* kd, const float p[3]) {
    KdNear n;
    return kd_nearest(kd, p, &n, 1) ? n.index : -1;
}

static bool build_curves(const HairBNodes* b, const Hair* h, const Surf* s, bool render, Curves* out) {
    Pts P = { 0 };
    if (!distribute(b, s, render, &P)) {
        pts_free(&P);
        return false;
    }
    const Mesh* m = s->m;
    mat4 ts, st;
    memcpy(ts.m, b->to_surface, sizeof ts.m);
    if (!mat4_inverse(ts, &st)) st = mat4_identity();
    // the points' triangle normal and island
    uint32_t n = P.count;
    float(*pn)[3] = malloc(sizeof *pn * (n + 1));
    int* pisl = malloc(sizeof *pisl * (n + 1));
    if (!pn || !pisl) {
        free(pn), free(pisl), pts_free(&P);
        return false;
    }
    for (uint32_t i = 0; i < n; i++) {
        float v0[3], v1[3], v2[3];
        const uint32_t* t = s->tri[P.tri[i]];
        sco(s, t[0], v0), sco(s, t[1], v1), sco(s, t[2], v2);
        normal_tri(pn[i], v0, v1, v2);
        pisl[i] = s->island[m->loops[t[0]]];
    }
    bool ok = true;
    if (b->kind == HBN_GENERATE) {
        // one straight guide (0,0,0) .. (0,0,length) resampled to the control points, up +Z, onto every point
        int cpn = b->control_points < 2 ? 2 : b->control_points;
        float gp[256][3], up[3] = { 0, 0, 1 };
        if (cpn > 256) cpn = 256;
        for (int j = 0; j < cpn; j++) {
            float f = (float)j / (float)(cpn - 1);
            gp[j][0] = gp[j][1] = 0.0f, gp[j][2] = b->hair_length * f;
        }
        for (uint32_t i = 0; i < n && ok; i++) {
            float rot[3][3];
            bool same = pn[i][0] == up[0] && pn[i][1] == up[1] && pn[i][2] == up[2];
            if (!same) rotation_between(rot, up, pn[i]);
            if (!(ok = curves_add(out, (uint32_t)cpn))) break;
            float(*cp)[3] = out->p + out->start[out->count - 1];
            for (int j = 0; j < cpn; j++) {
                float rr[3];
                if (!same) m3_mul(rr, rot, gp[j]);
                else memcpy(rr, gp[j], 12);
                for (int q = 0; q < 3; q++) cp[j][q] = 0.0f + 1.0f * rr[q] + P.co[i][q];
            }
            out->root_tri[out->count - 1] = P.tri[i];
            memcpy(out->root_bary[out->count - 1], P.bary[i], 12);
            out->root_guide[out->count - 1] = UINT32_MAX;
        }
        free(pn), free(pisl), pts_free(&P);
        return ok;
    }
    // the guides in the hair object's numbers
    const HairGuides* hg = &h->guides;
    Guides G = { 0 };
    G.count = hg->count;
    G.start = hg->start;
    G.p = malloc(sizeof *G.p * (hg->pt_count + 1));
    G.lengths = malloc(sizeof *G.lengths * (hg->pt_count + 1));
    G.up = malloc(sizeof *G.up * (hg->count + 1));
    G.group = malloc(sizeof *G.group * (hg->count + 1));
    if (!G.p || !G.lengths || !G.up || !G.group) ok = false;
    for (uint32_t k = 0; ok && k < hg->pt_count; k++) {
        vec3 q = mat4_mul_point(st, hg->pts[k]);
        G.p[k][0] = q.x, G.p[k][1] = q.y, G.p[k][2] = q.z;
    }
    for (uint32_t c = 0; ok && c < hg->count; c++) {
        uint32_t a = hg->start[c], cn = hg->start[c + 1] - a;
        float acc = 0.0f;
        for (uint32_t i = 0; i + 1 < cn; i++) {
            float d[3];
            v_sub(d, G.p[a + i + 1], G.p[a + i]);
            acc += v_len(d);
            G.lengths[a - c + i] = acc;
        }
    }
    // the roots, the points' kd-tree, the distance to the guides
    float(*roots)[3] = ok ? malloc(sizeof *roots * (G.count + 1)) : NULL;
    if (!roots) ok = false;
    for (uint32_t c = 0; ok && c < G.count; c++) memcpy(roots[c], G.p[G.start[c]], 12);
    KdTree kroots = { 0 };
    if (ok && G.count) ok = kd_make(&kroots, (const f3*)roots, NULL, (int)G.count);
    bool* keep = ok ? malloc(n + 1) : NULL;
    if (!keep) ok = false;
    for (uint32_t i = 0; ok && i < n; i++) {
        keep[i] = true;
        if (b->distance_to_guides != 0.0f && G.count) {
            KdNear nn;
            if (kd_nearest(&kroots, P.co[i], &nn, 1) && nn.dist > b->distance_to_guides) keep[i] = false;
        }
    }
    // Q: the points kept, in order
    uint32_t qn = 0;
    uint32_t* q = ok ? malloc(sizeof *q * (n + 1)) : NULL;
    if (!q) ok = false;
    for (uint32_t i = 0; ok && i < n; i++)
        if (keep[i]) q[qn++] = i;
    float(*qco)[3] = ok ? malloc(sizeof *qco * (qn + 1)) : NULL;
    if (!qco) ok = false;
    for (uint32_t j = 0; ok && j < qn; j++) memcpy(qco[j], P.co[q[j]], 12);
    KdTree kq = { 0 };
    if (ok && qn) ok = kd_make(&kq, (const f3*)qco, NULL, (int)qn);
    // the point nearest each root, the root nearest each point: the mutual ones become copies of their guide
    int* root_q = ok ? malloc(sizeof *root_q * (G.count + 1)) : NULL;
    if (!root_q) ok = false;
    for (uint32_t c = 0; ok && c < G.count; c++) root_q[c] = qn ? nearest_index(&kq, roots[c]) : -1;
    // the guides' up vectors and groups
    for (uint32_t c = 0; ok && c < G.count; c++) {
        G.up[c][0] = 0.0f, G.up[c][1] = 0.0f, G.up[c][2] = 1.0f;
        if (b->follow_normal) { // the vertex normals sampled at the attachment UV (none found or several: 0, a reflection)
            uint32_t t;
            float w[3];
            G.up[c][2] = 0.0f;
            if (uv_lookup(s, hg->uv[c], &t, w)) {
                const float *n0 = s->vnrm[m->loops[s->tri[t][0]]], *n1 = s->vnrm[m->loops[s->tri[t][1]]],
                            *n2 = s->vnrm[m->loops[s->tri[t][2]]];
                for (int k = 0; k < 3; k++) G.up[c][k] = n0[k] * w[0] + n1[k] * w[1] + n2[k] * w[2];
                v_norm(G.up[c]); // measured: normalized (unnormalized, the curves were up to 9 mm off)
            }
        }
        G.group[c] = b->part_islands && root_q[c] >= 0 ? pisl[q[root_q[c]]] : 0;
    }
    // a kd-tree of the roots per group
    int ngroups = 0;
    int* gid = NULL;       // the distinct groups
    KdTree* gkd = NULL;
    int* gcount = NULL;
    if (ok) {
        gid = malloc(sizeof *gid * (G.count + 1));
        gkd = calloc((size_t)G.count + 1, sizeof *gkd);
        gcount = calloc((size_t)G.count + 1, sizeof *gcount);
        ok = gid && gkd && gcount;
        for (uint32_t c = 0; ok && c < G.count; c++) {
            int k = 0;
            while (k < ngroups && gid[k] != G.group[c]) k++;
            if (k == ngroups) gid[ngroups++] = G.group[c];
        }
        float(*gp)[3] = malloc(sizeof *gp * (G.count + 1));
        int* gi = malloc(sizeof *gi * (G.count + 1));
        for (int k = 0; ok && gp && gi && k < ngroups; k++) {
            int cnt = 0;
            for (uint32_t c = 0; c < G.count; c++)
                if (G.group[c] == gid[k]) memcpy(gp[cnt], roots[c], 12), gi[cnt++] = (int)c;
            gcount[k] = cnt;
            ok = kd_make(&gkd[k], (const f3*)gp, gi, cnt);
        }
        if (!gp || !gi) ok = false;
        free(gp), free(gi);
    }
    // the guide copies (the points nearest each guide's root, mutually) first, then the interpolated ones in the points'
    // order. A copy is dropped where the density mask at its guide's attachment UV is below a random 0..0.01 (no UV
    // found or several triangles there: 0, so dropped)
    float zero[3] = { 0, 0, 1 };
    uint32_t* copies = ok ? malloc(sizeof *copies * (qn + 1)) : NULL;
    bool* is_copy = ok ? calloc((size_t)qn + 1, 1) : NULL;
    uint32_t ncopies = 0;
    if (!copies || !is_copy) ok = false;
    for (uint32_t j = 0; ok && j < qn; j++) {
        int r = G.count ? nearest_index(&kroots, qco[j]) : -1;
        if (r >= 0 && root_q[r] == (int)j) {
            is_copy[j] = true;
            uint32_t t;
            float w[3], mask = 0.0f;
            if (uv_lookup(s, hg->uv[r], &t, w)) {
                if (s->mask) {
                    const float* mk = s->mask;
                    mask = mk[m->loops[s->tri[t][0]]] * w[0] + mk[m->loops[s->tri[t][1]]] * w[1] + mk[m->loops[s->tri[t][2]]] * w[2];
                } else {
                    mask = b->density_mask * w[0] + b->density_mask * w[1] + b->density_mask * w[2];
                }
            }
            // Random Value 0..0.01: hash(seed 0, ID = the root's) (measured)
            float rnd = (float)hash2(0u, G.start[r]) / (float)0xFFFFFFFFu * (0.01f - 0.0f) + 0.0f;
            if (!(rnd > mask)) copies[ncopies++] = (uint32_t)r;
        }
    }
    for (uint32_t k = 0; ok && k < ncopies; k++) { // the guide itself at its root
        uint32_t c = copies[k];
        float upz[3] = { 0, 0, 0 }; // Interpolate Curves.003: up vectors 0, one neighbor, group 0
        if (!(ok = copy_guide(&G, &kroots, (int)G.count, c, roots[c], upz, out))) break;
        out->root_tri[out->count - 1] = UINT32_MAX;
        out->root_guide[out->count - 1] = c;
    }
    for (uint32_t j = 0; ok && j < qn; j++) {
        if (is_copy[j]) continue;
        uint32_t i = q[j];
        int grp = b->part_islands ? pisl[i] : 0, k = 0;
        while (k < ngroups && gid[k] != grp) k++;
        const float* up = b->follow_normal ? pn[i] : zero;
        uint32_t before = out->count;
        ok = interpolate_one(&G, k < ngroups ? &gkd[k] : NULL, k < ngroups ? gcount[k] : 0, qco[j], up, b->guides_k, out);
        if (ok && out->count == before) ok = curves_add(out, 1) && (memcpy(out->p[out->start[out->count - 1]], qco[j], 12), true);
        if (ok) {
            out->root_tri[out->count - 1] = P.tri[i];
            memcpy(out->root_bary[out->count - 1], P.bary[i], 12);
            out->root_guide[out->count - 1] = UINT32_MAX;
        }
    }
    for (int k = 0; gkd && k < ngroups; k++) free(gkd[k].n);
    free(gkd), free(gid), free(gcount), free(copies), free(is_copy), free(root_q), free(kq.n), free(qco), free(q), free(keep), free(kroots.n);
    free(roots), free(G.p), free(G.lengths), free(G.up), free(G.group), free(pn), free(pisl);
    pts_free(&P);
    return ok;
}

bool hair_bnodes_build(const HairBNodes* b, const Hair* h, const Mesh* m, bool render, HairPsysStrands* out) {
    memset(out, 0, sizeof *out);
    if (!b || !m || !m->vert_count) return false;
    if (b->kind == HBN_INTERPOLATE && (h->guides.count == 0 || b->guide_count != h->guides.count)) return false;
    Surf s;
    Curves c = { 0 };
    bool ok = surf_make(&s, m, b->mask_attr);
    if (ok && b->surface_relative) {
        mat4 ts;
        memcpy(ts.m, b->to_surface, sizeof ts.m);
        if (mat4_inverse(ts, &s.rel)) {
            s.relative = true;
            // the vertex normals again, in the hair object's space
            for (uint32_t v = 0; v < m->vert_count; v++) s.vnrm[v][0] = s.vnrm[v][1] = s.vnrm[v][2] = 0.0f;
            surf_normals(&s);
        }
    }
    ok = ok && build_curves(b, h, &s, render, &c);
    if (ok && c.count) {
        int maxp = 1;
        for (uint32_t i = 0; i < c.count; i++) {
            int k = (int)(c.start[i + 1] - c.start[i]);
            if (k > maxp) maxp = k;
        }
        out->count = c.count;
        out->points = maxp;
        out->pts = malloc(sizeof *out->pts * (size_t)c.count * maxp);
        out->n = malloc(sizeof *out->n * c.count);
        out->tri = malloc(sizeof *out->tri * c.count);
        out->bary = malloc(sizeof *out->bary * c.count);
        out->len = malloc(sizeof *out->len * c.count);
        out->parents_drawn = true;
        ok = out->pts && out->n && out->tri && out->bary && out->len;
        mat4 ts;
        memcpy(ts.m, b->to_surface, sizeof ts.m);
        for (uint32_t i = 0; ok && i < c.count; i++) {
            uint32_t a = c.start[i], k = c.start[i + 1] - a;
            vec3* o = out->pts + (size_t)i * maxp;
            float len = 0.0f;
            for (int j = 0; j < maxp; j++) {
                const float* p = c.p[a + ((uint32_t)j < k ? (uint32_t)j : k - 1)];
                o[j] = mat4_mul_point(ts, v3(p[0], p[1], p[2]));
                if (j > 0 && (uint32_t)j < k) len += v3_len(v3_sub(o[j], o[j - 1]));
            }
            out->n[i] = (uint16_t)k; // a one point curve (a point without guides in its island) isn't drawn
            out->len[i] = len;
            if (c.root_guide[i] != UINT32_MAX) {
                out->tri[i] = h->guides.tri[c.root_guide[i]];
                out->bary[i][0] = h->guides.bary[c.root_guide[i]][0], out->bary[i][1] = h->guides.bary[c.root_guide[i]][1];
            } else {
                // the Tlender triangle of the root: the one of its face holding the point
                uint32_t f = s.tri_face[c.root_tri[i]];
                vec3 rp = o[0];
                float best = INFINITY;
                out->tri[i] = UINT32_MAX;
                out->bary[i][0] = out->bary[i][1] = 0.0f;
                for (uint32_t t = 0; t < m->tri_count; t++) {
                    if (m->tri_face[t] != f) continue;
                    vec3 A = m->co[m->loops[m->rindices[3 * t]]], B = m->co[m->loops[m->rindices[3 * t + 1]]],
                         C = m->co[m->loops[m->rindices[3 * t + 2]]];
                    vec3 e1 = v3_sub(B, A), e2 = v3_sub(C, A), d = v3_sub(rp, A);
                    float d11 = v3_dot(e1, e1), d12 = v3_dot(e1, e2), d22 = v3_dot(e2, e2), dp1 = v3_dot(d, e1), dp2 = v3_dot(d, e2);
                    float den = d11 * d22 - d12 * d12;
                    if (den == 0.0f) continue;
                    float u = (d22 * dp1 - d12 * dp2) / den, v = (d11 * dp2 - d12 * dp1) / den;
                    float o2 = fmaxf(0.0f, -u) + fmaxf(0.0f, -v) + fmaxf(0.0f, u + v - 1.0f);
                    if (o2 < best) best = o2, out->tri[i] = t, out->bary[i][0] = u, out->bary[i][1] = v;
                }
            }
        }
        out->approx = s.ngon;
    }
    free(c.start), free(c.p), free(c.root_tri), free(c.root_bary), free(c.root_guide);
    surf_free(&s);
    if (!ok) hair_psys_strands_free(out);
    return ok;
}

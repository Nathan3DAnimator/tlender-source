// Mirror, Array, Solidify (Simple), Screw, Triangulate, Weld and Displace: the rules of Blender's MOD_*.cc (and
// mesh_mirror.cc) on Tlender's meshes. Subdivision Surface, Bevel and Boolean have their own files.
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "armature.h"
#include "mod_mesh.h"
#include "mod_ops.h"

// ---------------------------------------------------------------------------
// Small helpers
// ---------------------------------------------------------------------------

typedef struct U64Map { // key -> value (open addressing; keys != UINT64_MAX)
    uint64_t* k;
    uint32_t* v;
    uint32_t mask;
} U64Map;

static bool u64_init(U64Map* m, uint32_t n) {
    uint32_t c = 16;
    while (c < n * 2 + 2) c *= 2;
    m->k = malloc(sizeof *m->k * c);
    m->v = malloc(sizeof *m->v * c);
    m->mask = c - 1;
    if (!m->k || !m->v) {
        free(m->k);
        free(m->v);
        m->k = NULL;
        m->v = NULL;
        return false;
    }
    memset(m->k, 0xff, sizeof *m->k * c);
    return true;
}
static void u64_free(U64Map* m) {
    free(m->k);
    free(m->v);
}
static uint32_t* u64_slot(U64Map* m, uint64_t key, bool* found) {
    uint32_t i = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 37) & m->mask;
    while (m->k[i] != UINT64_MAX && m->k[i] != key) i = (i + 1) & m->mask;
    *found = m->k[i] == key;
    m->k[i] = key;
    return &m->v[i];
}
static uint64_t pairk(uint32_t a, uint32_t b) { return a < b ? ((uint64_t)a << 32 | b) : ((uint64_t)b << 32 | a); }

static uint32_t uf_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) {
        p[x] = p[p[x]];
        x = p[x];
    }
    return x;
}

// Faces of a mesh rebuilt through a vertex map (merges): consecutive repeats collapse, faces with < 3 corners and
// (dump_mapped) faces whose corners were all remapped onto vertices of an existing face (dup) leave. vmap: per input
// vertex its output vertex. Shared by Mirror (merge), Array (merge) and Weld.
static void face_remapped(MeshBuild* b, const Mesh* in, uint32_t f, const uint32_t* vmap, bool flip, const float uvoff[2],
                          bool mirror_u, bool mirror_v, const float mirror_off[2]) {
    uint32_t s = in->face_start[f], n = in->face_size[f];
    uint32_t vs[256];
    float uv[256][2];
    uint32_t* v = n <= 256 ? vs : malloc(sizeof *v * n);
    float (*u)[2] = n <= 256 ? uv : malloc(sizeof *u * n);
    if (!v || !u) {
        if (v != vs) free(v);
        if (u != uv) free(u);
        return;
    }
    uint32_t k = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint32_t l = flip ? s + (n - i) % n : s + i; // Blender's face flip: the first corner stays
        uint32_t vv = vmap[in->loops[l]];
        if (k && v[k - 1] == vv) continue;
        v[k] = vv;
        float cu = in->uv ? in->uv[l][0] : 0.0f, cv = in->uv ? in->uv[l][1] : 0.0f;
        if (mirror_u) cu = 1.0f - cu + mirror_off[0];
        if (mirror_v) cv = 1.0f - cv + mirror_off[1];
        u[k][0] = cu + (uvoff ? uvoff[0] : 0.0f);
        u[k][1] = cv + (uvoff ? uvoff[1] : 0.0f);
        k++;
    }
    while (k > 1 && v[k - 1] == v[0]) k--;
    if (k >= 3) mb_face(b, v, (const float(*)[2])u, k, in->face_mat ? in->face_mat[f] : 0, in->fflag ? in->fflag[f] : 0);
    if (v != vs) free(v);
    if (u != uv) free(u);
}

// The vertex set of a face as a sorted key (for the "dump if equal" rule)
static uint64_t face_set_hash(const uint32_t* v, uint32_t n) {
    uint64_t h = 0, x = 0;
    for (uint32_t i = 0; i < n; i++) {
        uint64_t q = (uint64_t)v[i] * 0x9E3779B97F4A7C15ull;
        h += q ^ (q >> 29);
        x ^= q;
    }
    return (h * 31 + x + n) | 1;
}

// ---------------------------------------------------------------------------
// Mirror
// ---------------------------------------------------------------------------

// The mesh cut by the plane (point p, normal nrm) with the side d > dist removed (Blender's bisect: vertices within
// dist snap onto the plane). False when nothing was cut away.
static bool bisect(const Mesh* in, Mesh* out, vec3 p, vec3 nrm, float dist, bool keep_groups) {
    uint32_t nv = in->vert_count;
    float* d = malloc(sizeof *d * (nv ? nv : 1));
    if (!d) return false;
    bool any_far = false;
    for (uint32_t v = 0; v < nv; v++) {
        d[v] = v3_dot(v3_sub(in->co[v], p), nrm);
        if (fabsf(d[v]) < dist) d[v] = 0.0f;
        any_far |= d[v] > 0.0f;
    }
    if (!any_far) {
        free(d);
        return false;
    }
    MeshBuild b;
    mb_init(&b, in, keep_groups, nv + 16, in->face_count, in->loop_count + 16);
    uint32_t* vmap = malloc(sizeof *vmap * (nv ? nv : 1));
    U64Map cut;
    if (!vmap || !u64_init(&cut, in->edge_count + 16)) {
        free(d);
        free(vmap);
        mb_free(&b);
        return false;
    }
    for (uint32_t v = 0; v < nv; v++) {
        vmap[v] = UINT32_MAX;
        if (d[v] > 0.0f) continue;
        vec3 c = in->co[v];
        if (d[v] == 0.0f) c = v3_sub(c, v3_scale(nrm, v3_dot(v3_sub(c, p), nrm))); // snapped
        vmap[v] = mb_vert(&b, c);
        mb_weights_copy(&b, vmap[v], in, v);
    }
    uint32_t vbuf[512];
    float ubuf[512][2];
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f], k = 0;
        if (2 * n > 512) continue;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = in->loops[s + i], c = in->loops[s + (i + 1) % n];
            if (d[a] <= 0.0f) {
                vbuf[k] = vmap[a];
                ubuf[k][0] = in->uv ? in->uv[s + i][0] : 0.0f;
                ubuf[k][1] = in->uv ? in->uv[s + i][1] : 0.0f;
                k++;
            }
            if ((d[a] < 0.0f && d[c] > 0.0f) || (d[a] > 0.0f && d[c] < 0.0f)) {
                float t = d[a] / (d[a] - d[c]);
                bool found;
                uint32_t* slot = u64_slot(&cut, pairk(a, c), &found);
                if (!found) {
                    *slot = mb_vert(&b, v3_add(in->co[a], v3_scale(v3_sub(in->co[c], in->co[a]), t)));
                    uint32_t sv[2] = { a, c };
                    float fw[2] = { 1.0f - t, t };
                    mb_weights_mix(&b, *slot, in, sv, fw, 2);
                }
                vbuf[k] = *slot;
                uint32_t l2 = s + (i + 1) % n;
                ubuf[k][0] = in->uv ? in->uv[s + i][0] * (1.0f - t) + in->uv[l2][0] * t : 0.0f;
                ubuf[k][1] = in->uv ? in->uv[s + i][1] * (1.0f - t) + in->uv[l2][1] * t : 0.0f;
                k++;
            }
        }
        if (k >= 3) mb_face(&b, vbuf, (const float(*)[2])ubuf, k, in->face_mat ? in->face_mat[f] : 0, in->fflag ? in->fflag[f] : 0);
    }
    mb_edge_attrs_from(&b, in, vmap);
    for (uint32_t e = 0; e < in->loose_count; e++)
        if (vmap[in->loose[e][0]] != UINT32_MAX && vmap[in->loose[e][1]] != UINT32_MAX)
            mb_loose(&b, vmap[in->loose[e][0]], vmap[in->loose[e][1]]);
    free(d);
    free(vmap);
    u64_free(&cut);
    return mb_finish(&b, out);
}

// The .L/.R partner of each group (itself when it has none or the partner is missing)
static int* group_flip_map(const Mesh* m) {
    if (!m->vgroup_count) return NULL;
    int* map = malloc(sizeof *map * (size_t)m->vgroup_count);
    if (!map) return NULL;
    for (int g = 0; g < m->vgroup_count; g++) {
        char other[TL_VGROUP_NAME_LEN];
        bone_mirror_name(m->vgroups[g].name, other, sizeof other);
        int o = mesh_vgroup_find(m, other);
        map[g] = o >= 0 ? o : g;
    }
    return map;
}

static bool mirror_axis(const Mesh* in, Mesh* out, const MirrorSettings* ms, int axis, mat4 frame, bool keep_groups) {
    mat4 inv;
    if (!mat4_inverse(frame, &inv)) inv = mat4_identity();
    vec3 scale = v3(1, 1, 1);
    v3_set(&scale, axis, -1.0f);
    mat4 T = mat4_mul(frame, mat4_mul(mat4_scale(scale), inv));
    Mesh cut;
    memset(&cut, 0, sizeof cut);
    const Mesh* src = in;
    if (ms->bisect & (1 << axis)) {
        vec3 p = v3(frame.m[12], frame.m[13], frame.m[14]);
        vec3 nrm = v3_norm(v3(inv.m[axis], inv.m[4 + axis], inv.m[8 + axis])); // the gradient of the mirror coordinate
        if (ms->flip & (1 << axis)) nrm = v3_scale(nrm, -1.0f);
        // Blender keeps the non-mirrored side (+axis) without Flip: the far side is -axis
        if (bisect(in, &cut, p, v3_scale(nrm, -1.0f), ms->bisect_dist, keep_groups)) src = &cut;
        else mesh_free(&cut);
    }
    uint32_t n = src->vert_count;
    vec3* co = malloc(sizeof *co * (2 * (size_t)n + 1));
    uint32_t* vmap = malloc(sizeof *vmap * (2 * (size_t)n + 1));
    uint32_t* outv = malloc(sizeof *outv * (2 * (size_t)n + 1));
    if (!co || !vmap || !outv) {
        free(co);
        free(vmap);
        free(outv);
        if (src == &cut) mesh_free(&cut);
        return false;
    }
    float tol2 = ms->merge ? ms->merge_dist * ms->merge_dist : -1.0f;
    for (uint32_t v = 0; v < n; v++) {
        co[v] = src->co[v];
        co[n + v] = mat4_mul_point(T, src->co[v]);
        vmap[v] = v;
        vmap[n + v] = n + v;
        vec3 dd = v3_sub(co[v], co[n + v]);
        if (v3_dot(dd, dd) < tol2) { // merged: both at the midpoint, the copy maps onto the original
            co[v] = v3_scale(v3_add(co[v], co[n + v]), 0.5f);
            vmap[n + v] = v;
        }
    }
    MeshBuild b;
    mb_init(&b, src, keep_groups, 2 * n, 2 * src->face_count, 2 * src->loop_count);
    for (uint32_t v = 0; v < 2 * n; v++) outv[v] = vmap[v] == v ? mb_vert(&b, co[v]) : UINT32_MAX;
    for (uint32_t v = n; v < 2 * n; v++)
        if (outv[v] == UINT32_MAX) outv[v] = outv[vmap[v]];
    int* gflip = ms->vgroups && keep_groups ? group_flip_map(src) : NULL;
    for (uint32_t v = 0; v < n; v++) {
        mb_weights_copy(&b, outv[v], src, v);
        if (vmap[n + v] != n + v) { // merged: each group and its mirror share their mean (Blender's BKE_defvert_flip_merged)
            for (int g = 0; gflip && g < b.ngroups; g++)
                if (gflip[g] != g) mb_weight_set(&b, g, outv[v], 0.5f * (src->vgroups[g].w[v] + src->vgroups[gflip[g]].w[v]));
            continue;
        }
        for (int g = 0; g < b.ngroups; g++) mb_weight_set(&b, g, outv[n + v], src->vgroups[gflip ? gflip[g] : g].w[v]);
    }
    free(gflip);
    float off[2] = { ms->offset_u, ms->offset_v }, moff[2] = { ms->mirror_offset_u, ms->mirror_offset_v };
    for (uint32_t f = 0; f < src->face_count; f++) face_remapped(&b, src, f, outv, false, NULL, false, false, moff);
    // The mirrored copies: faces whose corners all merged onto the original half are dumped (Blender's
    // MESH_MERGE_VERTS_DUMP_IF_MAPPED)
    uint32_t* mapped = malloc(sizeof *mapped * (n ? n : 1));
    for (uint32_t v = 0; mapped && v < n; v++) mapped[v] = outv[n + v];
    for (uint32_t f = 0; mapped && f < src->face_count; f++) {
        uint32_t s = src->face_start[f], k = src->face_size[f], all = 1;
        for (uint32_t i = 0; i < k && all; i++) all = vmap[n + src->loops[s + i]] != n + src->loops[s + i];
        if (all) continue;
        face_remapped(&b, src, f, mapped, true, off, ms->mirror_u, ms->mirror_v, moff);
    }
    // edges and loose edges of both halves
    mb_edge_attrs_from(&b, src, outv);
    if (mapped) mb_edge_attrs_from(&b, src, mapped);
    for (uint32_t e = 0; e < src->loose_count; e++) {
        mb_loose(&b, outv[src->loose[e][0]], outv[src->loose[e][1]]);
        if (mapped) mb_loose(&b, mapped[src->loose[e][0]], mapped[src->loose[e][1]]);
    }
    free(mapped);
    free(co);
    free(vmap);
    free(outv);
    bool ok = mb_finish(&b, out);
    if (src == &cut) mesh_free(&cut);
    return ok;
}

bool mod_mirror_positions(const Mesh* in, const MirrorSettings* ms, mat4 frame, vec3* out, uint32_t out_count,
                          uint64_t* merged_key) {
    int axis = ms->axis == 1 ? 0 : ms->axis == 2 ? 1 : ms->axis == 4 ? 2 : -1;
    if (axis < 0 || (ms->bisect & (1 << axis))) return false;
    mat4 inv;
    if (!mat4_inverse(frame, &inv)) inv = mat4_identity();
    vec3 scale = v3(1, 1, 1);
    v3_set(&scale, axis, -1.0f);
    mat4 T = mat4_mul(frame, mat4_mul(mat4_scale(scale), inv)); // as mirror_axis
    float tol2 = ms->merge ? ms->merge_dist * ms->merge_dist : -1.0f;
    uint32_t n = in->vert_count, merged = 0;
    for (uint32_t v = 0; v < n; v++) {
        vec3 dd = v3_sub(in->co[v], mat4_mul_point(T, in->co[v]));
        merged += v3_dot(dd, dd) < tol2 ? 1u : 0u;
    }
    if (out_count != 2 * n - merged) return false;
    uint64_t h = 1469598103934665603ull;
    uint32_t at = n;
    for (uint32_t v = 0; v < n; v++) {
        vec3 p = in->co[v], q = mat4_mul_point(T, p);
        vec3 dd = v3_sub(p, q);
        if (v3_dot(dd, dd) < tol2) {
            out[v] = v3_scale(v3_add(p, q), 0.5f);
            h = (h ^ v) * 1099511628211ull;
        } else {
            out[v] = p;
            out[at++] = q;
        }
    }
    *merged_key = (h ^ merged) * 1099511628211ull;
    return true;
}

bool mod_mirror(const Mesh* in, Mesh* out, const MirrorSettings* ms, mat4 frame, bool keep_groups) {
    if (!(ms->axis & 7)) return false;
    Mesh a, c;
    memset(&a, 0, sizeof a);
    memset(&c, 0, sizeof c);
    const Mesh* cur = in;
    bool any = false;
    for (int axis = 0; axis < 3; axis++) {
        if (!(ms->axis & (1 << axis))) continue;
        Mesh* dst = cur == &a ? &c : &a;
        if (!mirror_axis(cur, dst, ms, axis, frame, keep_groups)) {
            mesh_free(dst);
            memset(dst, 0, sizeof *dst);
            continue;
        }
        if (cur != in) {
            mesh_free((Mesh*)cur);
            memset((Mesh*)cur, 0, sizeof(Mesh));
        }
        cur = dst;
        any = true;
    }
    if (!any) return false;
    *out = *cur;
    memset((Mesh*)cur, 0, sizeof(Mesh));
    return true;
}

// ---------------------------------------------------------------------------
// Array
// ---------------------------------------------------------------------------

static void mesh_bounds(const Mesh* m, vec3* lo, vec3* hi) {
    *lo = v3(FLT_MAX, FLT_MAX, FLT_MAX);
    *hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    for (uint32_t v = 0; v < m->vert_count; v++) {
        *lo = v3(fminf(lo->x, m->co[v].x), fminf(lo->y, m->co[v].y), fminf(lo->z, m->co[v].z));
        *hi = v3(fmaxf(hi->x, m->co[v].x), fmaxf(hi->y, m->co[v].y), fmaxf(hi->z, m->co[v].z));
    }
    if (!m->vert_count) *lo = *hi = v3(0, 0, 0);
}

// For each vertex of the copy (moved by `step`), the closest original vertex within dist (Blender's array doubles:
// computed once between the first two copies and used for every pair). UINT32_MAX: none.
static uint32_t* array_doubles(const Mesh* m, mat4 step, float dist) {
    uint32_t n = m->vert_count;
    uint32_t* map = malloc(sizeof *map * (n ? n : 1));
    if (!map) return NULL;
    float cell = dist > 1e-9f ? dist : 1e-9f;
    U64Map grid;
    uint32_t* next = malloc(sizeof *next * (n ? n : 1));
    if (!next || !u64_init(&grid, n + 1)) {
        free(map);
        free(next);
        return NULL;
    }
#define CELL(c) ((int64_t)floorf((c) / cell))
#define GKEY(x, y, z) ((((uint64_t)(x) & 0x1fffff) << 42) | (((uint64_t)(y) & 0x1fffff) << 21) | ((uint64_t)(z) & 0x1fffff))
    for (uint32_t v = 0; v < n; v++) {
        bool found;
        uint32_t* head = u64_slot(&grid, GKEY(CELL(m->co[v].x), CELL(m->co[v].y), CELL(m->co[v].z)), &found);
        next[v] = found ? *head : UINT32_MAX;
        *head = v;
    }
    for (uint32_t v = 0; v < n; v++) {
        vec3 p = mat4_mul_point(step, m->co[v]);
        int64_t cx = CELL(p.x), cy = CELL(p.y), cz = CELL(p.z);
        float best = dist * dist;
        uint32_t bi = UINT32_MAX;
        for (int dx = -1; dx <= 1; dx++)
            for (int dy = -1; dy <= 1; dy++)
                for (int dz = -1; dz <= 1; dz++) {
                    bool found;
                    uint64_t key = GKEY(cx + dx, cy + dy, cz + dz);
                    uint32_t i = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 37) & grid.mask;
                    while (grid.k[i] != UINT64_MAX && grid.k[i] != key) i = (i + 1) & grid.mask;
                    found = grid.k[i] == key;
                    for (uint32_t w = found ? grid.v[i] : UINT32_MAX; w != UINT32_MAX; w = next[w]) {
                        vec3 d = v3_sub(m->co[w], p);
                        float d2 = v3_dot(d, d);
                        if (d2 < best || (d2 == best && bi != UINT32_MAX && w < bi)) {
                            best = d2;
                            bi = w;
                        }
                    }
                }
        map[v] = bi;
    }
#undef CELL
#undef GKEY
    u64_free(&grid);
    free(next);
    return map;
}

static mat4 mat4_pow(mat4 m, int k) {
    mat4 r = mat4_identity();
    for (int i = 0; i < k; i++) r = mat4_mul(r, m);
    return r;
}

static void append_cap(MeshBuild* b, const Mesh* cap, mat4 frame, const Mesh* like) {
    uint32_t base = b->nv;
    uint32_t* map = malloc(sizeof *map * (cap->vert_count ? cap->vert_count : 1));
    if (!map) return;
    for (uint32_t v = 0; v < cap->vert_count; v++) map[v] = mb_vert(b, mat4_mul_point(frame, cap->co[v]));
    (void)base;
    (void)like;
    for (uint32_t f = 0; f < cap->face_count; f++) face_remapped(b, cap, f, map, false, NULL, false, false, (const float[2]){ 0, 0 });
    free(map);
}

bool mod_array(const Mesh* in, Mesh* out, const ArraySettings* as, mat4 object_offset, const Mesh* start_cap,
               mat4 start_frame, const Mesh* end_cap, mat4 end_frame, bool keep_groups) {
    vec3 lo, hi;
    mesh_bounds(in, &lo, &hi);
    vec3 t = v3(0, 0, 0);
    if (as->use_constant) t = v3_add(t, as->constant);
    if (as->use_relative) t = v3_add(t, v3_mul(as->relative, v3_sub(hi, lo)));
    mat4 offset = mat4_translate(t);
    if (as->use_object) offset = mat4_mul(offset, object_offset);
    int count = as->count;
    if (as->fit == ARRAY_FIT_LENGTH || as->fit == ARRAY_FIT_CURVE) { // (the curve's length comes in as->length)
        float dist = v3_len(v3(offset.m[12], offset.m[13], offset.m[14]));
        count = dist > FLT_EPSILON ? (int)((as->length + FLT_EPSILON) / dist) + 1 : 1;
    }
    if (count < 1) count = 1;
    if (count > 100000) count = 100000;
    if (count == 1 && !start_cap && !end_cap) return false;
    uint32_t nv = in->vert_count;
    uint64_t total = (uint64_t)nv * (uint64_t)count;
    if (total > 200000000ull) return false;
    uint32_t* doubles = as->merge && count > 1 ? array_doubles(in, offset, as->merge_dist) : NULL;
    // Merge map over all copies: vertex (k, v) -> (k - 1, doubles[v]) followed down
    uint32_t* target = malloc(sizeof *target * (size_t)(total ? total : 1));
    if (!target) {
        free(doubles);
        return false;
    }
    for (uint64_t i = 0; i < total; i++) target[i] = (uint32_t)i;
    if (doubles) {
        for (int k = 1; k < count; k++)
            for (uint32_t v = 0; v < nv; v++)
                if (doubles[v] != UINT32_MAX) target[(uint64_t)k * nv + v] = target[(uint64_t)(k - 1) * nv + doubles[v]];
        if (as->merge_first_last && count > 2) { // the last copy's vertices onto the first's
            mat4 back = mat4_pow(offset, count - 1);
            uint32_t* dl = array_doubles(in, back, as->merge_dist);
            for (uint32_t v = 0; dl && v < nv; v++) {
                uint64_t i = (uint64_t)(count - 1) * nv + v;
                if (dl[v] != UINT32_MAX && target[i] == i) target[i] = target[dl[v]];
            }
            free(dl);
        }
    }
    MeshBuild b;
    mb_init(&b, in, keep_groups, (uint32_t)total, in->face_count * (uint32_t)count, in->loop_count * (uint32_t)count);
    uint32_t* outv = malloc(sizeof *outv * (size_t)(total ? total : 1));
    if (!outv) {
        free(doubles);
        free(target);
        mb_free(&b);
        return false;
    }
    mat4 cur = mat4_identity();
    for (int k = 0; k < count; k++) {
        for (uint32_t v = 0; v < nv; v++) {
            uint64_t i = (uint64_t)k * nv + v;
            if (target[i] != i) {
                outv[i] = outv[target[i]];
                continue;
            }
            outv[i] = mb_vert(&b, mat4_mul_point(cur, in->co[v]));
            mb_weights_copy(&b, outv[i], in, v);
        }
        cur = mat4_mul(cur, offset);
    }
    // Faces of each copy; with merging, a copy's face over the same vertices as an existing face leaves (Blender's
    // MESH_MERGE_VERTS_DUMP_IF_EQUAL)
    U64Map faces = { 0 };
    bool use_set = doubles && u64_init(&faces, in->face_count * (uint32_t)count + 16);
    for (int k = 0; k < count; k++) {
        float uvoff[2] = { as->offset_u * (float)k, as->offset_v * (float)k };
        uint32_t* map = &outv[(uint64_t)k * nv];
        for (uint32_t f = 0; f < in->face_count; f++) {
            if (use_set) {
                uint32_t s = in->face_start[f], n = in->face_size[f], vv[256];
                bool mapped_all = true;
                for (uint32_t i = 0; i < n && i < 256; i++) {
                    vv[i] = map[in->loops[s + i]];
                    uint64_t gi = (uint64_t)k * nv + in->loops[s + i];
                    mapped_all &= target[gi] != gi;
                }
                if (n <= 256) {
                    bool found;
                    uint32_t* slot = u64_slot(&faces, face_set_hash(vv, n), &found);
                    if (found && mapped_all) continue;
                    *slot = f;
                }
            }
            face_remapped(&b, in, f, map, false, uvoff, false, false, (const float[2]){ 0, 0 });
        }
        mb_edge_attrs_from(&b, in, map);
        for (uint32_t e = 0; e < in->loose_count; e++) mb_loose(&b, map[in->loose[e][0]], map[in->loose[e][1]]);
    }
    if (use_set) u64_free(&faces);
    if (start_cap) append_cap(&b, start_cap, mat4_mul(mat4_identity(), start_frame), in);
    if (end_cap) append_cap(&b, end_cap, mat4_mul(mat4_pow(offset, count - 1), mat4_mul(offset, end_frame)), in);
    free(doubles);
    free(target);
    free(outv);
    return mb_finish(&b, out);
}

// ---------------------------------------------------------------------------
// Solidify (Simple)
// ---------------------------------------------------------------------------

// Even Thickness: each vertex's offset scaled by the corner-angle weighted 1 / cos of its faces' angle to the vertex
// normal (Blender's vert_angles / shell_angle_to_dist). NULL without Even Thickness (or memory): every factor 1.
static float* solidify_even_factors(const Mesh* in, const SolidifySettings* ss, const vec3* vn) {
    if (!ss->even) return NULL;
    uint32_t nv = in->vert_count;
    float* fac = malloc(sizeof *fac * nv);
    float* acc = calloc(nv, sizeof *acc);
    if (fac && acc) {
        for (uint32_t v = 0; v < nv; v++) fac[v] = 0.0f;
        for (uint32_t f = 0; f < in->face_count; f++) {
            uint32_t s = in->face_start[f], k = in->face_size[f];
            vec3 fn = mesh_face_normal(in, f);
            for (uint32_t i = 0; i < k; i++) {
                uint32_t v = in->loops[s + i];
                vec3 a = v3_sub(in->co[in->loops[s + (i + k - 1) % k]], in->co[v]);
                vec3 c = v3_sub(in->co[in->loops[s + (i + 1) % k]], in->co[v]);
                float la = v3_len(a), lc = v3_len(c);
                if (la < 1e-20f || lc < 1e-20f) continue;
                float ang = acosf(clampf(v3_dot(a, c) / (la * lc), -1.0f, 1.0f));
                float cs = clampf(v3_dot(fn, vn[v]), -1.0f, 1.0f);
                float dist = cs > 1e-6f ? 1.0f / cs : 1.0f;
                fac[v] += ang * dist;
                acc[v] += ang;
            }
        }
        for (uint32_t v = 0; v < nv; v++) fac[v] = acc[v] > 0.0f ? fac[v] / acc[v] : 1.0f;
    }
    free(acc);
    return fac;
}

// The two layers' offsets along the vertex normal (Blender's ofs_orig / ofs_new)
static void solidify_offsets(const SolidifySettings* ss, float* ofs_orig, float* ofs_new) {
    float t = ss->thickness;
    *ofs_orig = -(((-ss->offset + 1.0f) * 0.5f) * t);
    *ofs_new = t + *ofs_orig;
}

bool mod_solidify_positions(const Mesh* in, const SolidifySettings* ss, vec3* out, uint32_t out_count) {
    uint32_t nv = in->vert_count;
    if (!nv || !in->face_count) return false;
    bool* used = calloc(nv, sizeof *used);
    if (!used) return false;
    for (uint32_t l = 0; l < in->loop_count; l++) used[in->loops[l]] = true;
    uint32_t n = nv;
    for (uint32_t v = 0; v < nv; v++) n += used[v];
    vec3* vn = n == out_count ? mod_vertex_normals(in) : NULL;
    if (!vn) {
        free(used);
        return false;
    }
    float* fac = solidify_even_factors(in, ss, vn);
    float ofs_orig, ofs_new;
    solidify_offsets(ss, &ofs_orig, &ofs_new);
    // the order of mod_solidify's mb_vert calls: the first layer, then the second layer's used vertices
    for (uint32_t v = 0; v < nv; v++) {
        float s = fac ? fac[v] : 1.0f;
        out[v] = v3_add(in->co[v], v3_scale(vn[v], ofs_orig * s));
    }
    uint32_t k = nv;
    for (uint32_t v = 0; v < nv; v++) {
        if (!used[v]) continue;
        float s = fac ? fac[v] : 1.0f;
        out[k++] = v3_add(in->co[v], v3_scale(vn[v], ofs_new * s));
    }
    free(vn);
    free(fac);
    free(used);
    return true;
}

bool mod_solidify(const Mesh* in, Mesh* out, const SolidifySettings* ss, bool keep_groups) {
    uint32_t nv = in->vert_count;
    if (!nv || !in->face_count) return false;
    vec3* vn = mod_vertex_normals(in);
    EdgeFaces ef;
    if (!vn || !mod_edge_faces(in, &ef)) {
        free(vn);
        return false;
    }
    float* fac = solidify_even_factors(in, ss, vn);
    float ofs_orig, ofs_new;
    solidify_offsets(ss, &ofs_orig, &ofs_new);
    MeshBuild b;
    mb_init(&b, in, keep_groups, 2 * nv, 2 * in->face_count + in->edge_count, 2 * in->loop_count + 4 * in->edge_count);
    uint32_t* map0 = malloc(sizeof *map0 * nv);
    uint32_t* map1 = malloc(sizeof *map1 * nv);
    bool* used = calloc(nv, sizeof *used);
    if (!map0 || !map1 || !used) {
        free(vn);
        free(fac);
        free(map0);
        free(map1);
        free(used);
        mod_edge_faces_free(&ef);
        mb_free(&b);
        return false;
    }
    for (uint32_t l = 0; l < in->loop_count; l++) used[in->loops[l]] = true;
    for (uint32_t v = 0; v < nv; v++) {
        float s = fac ? fac[v] : 1.0f;
        map0[v] = mb_vert(&b, v3_add(in->co[v], v3_scale(vn[v], ofs_orig * s)));
        mb_weights_copy(&b, map0[v], in, v);
    }
    for (uint32_t v = 0; v < nv; v++) {
        float s = fac ? fac[v] : 1.0f;
        map1[v] = used[v] ? mb_vert(&b, v3_add(in->co[v], v3_scale(vn[v], ofs_new * s))) : map0[v];
        if (used[v]) mb_weights_copy(&b, map1[v], in, v);
    }
    // The layer moved along -normal faces inward (its corners reversed); the other keeps the winding
    bool flip0 = ofs_orig < ofs_new || (ofs_orig == ofs_new && ss->offset <= 0.0f);
    bool flipall = ss->flip; // Flip Normals: every face reversed
    if (!ss->rim_only)
        for (uint32_t f = 0; f < in->face_count; f++) {
            face_remapped(&b, in, f, map0, flip0 != flipall, NULL, false, false, (const float[2]){ 0, 0 });
            face_remapped(&b, in, f, map1, !flip0 != flipall, NULL, false, false, (const float[2]){ 0, 0 });
            if (ss->material_offset) {
                b.fmat[b.nf - (flip0 ? 2 : 1)] = (uint16_t)((int)b.fmat[b.nf - (flip0 ? 2 : 1)] + ss->material_offset);
            }
        }
    // Rim: a quad per boundary edge between the two layers, wound like the face it borders
    if (ss->rim || ss->rim_only)
        for (uint32_t l = 0; l < in->loop_count; l++) {
            uint32_t e = ef.loop_edge[l];
            if (e >= in->edge_count || ef.uses[e] != 1) continue;
            uint32_t f = ef.loop_face[l];
            uint32_t a = in->loops[l], c = in->loops[mesh_loop_next(in, f, l)];
            uint32_t q[4];
            if (flip0 != flipall) q[0] = map1[a], q[1] = map0[a], q[2] = map0[c], q[3] = map1[c];
            else q[0] = map0[a], q[1] = map1[a], q[2] = map1[c], q[3] = map0[c];
            int mat = (int)(in->face_mat ? in->face_mat[f] : 0) + ss->material_offset_rim;
            mb_face(&b, q, NULL, 4, (uint16_t)(mat < 0 ? 0 : mat), in->fflag ? in->fflag[f] : 0);
        }
    mb_edge_attrs_from(&b, in, map0);
    mb_edge_attrs_from(&b, in, map1);
    free(vn);
    free(fac);
    free(map0);
    free(map1);
    free(used);
    mod_edge_faces_free(&ef);
    return mb_finish(&b, out);
}

// ---------------------------------------------------------------------------
// Screw
// ---------------------------------------------------------------------------

bool mod_screw(const Mesh* in, Mesh* out, const ScrewSettings* ss, mat4 axis_frame, bool use_object, bool render,
               bool keep_groups) {
    int steps = render ? ss->render_steps : ss->steps;
    int iter = ss->iterations > 0 ? ss->iterations : 1;
    if (steps < 1) steps = 1;
    uint32_t nedges = in->edge_count + in->loose_count;
    if (!in->vert_count || !nedges) return false;
    vec3 axis = v3(0, 0, 0);
    v3_set(&axis, ss->axis % 3, 1.0f);
    vec3 origin = v3(0, 0, 0);
    if (use_object) {
        axis = v3_norm(mat4_mul_dir(axis_frame, axis));
        origin = v3(axis_frame.m[12], axis_frame.m[13], axis_frame.m[14]);
    }
    float angle = ss->angle * (float)iter;
    float offset = ss->screw_offset * (float)iter;
    if (use_object && ss->object_offset) offset = v3_dot(origin, axis) * (float)iter;
    int step_tot = steps * iter;
    bool close = fabsf(offset) <= FLT_EPSILON * 100.0f && fabsf(fabsf(ss->angle) - 2.0f * TL_PI) <= FLT_EPSILON * 100.0f && step_tot > 3;
    int rings = close ? step_tot : step_tot + 1;
    uint32_t nv = in->vert_count;
    uint64_t total = (uint64_t)nv * (uint64_t)rings;
    if (total > 100000000ull) return false;
    MeshBuild b;
    mb_init(&b, in, keep_groups, (uint32_t)total, nedges * (uint32_t)step_tot, 4 * nedges * (uint32_t)step_tot);
    uint32_t* map = malloc(sizeof *map * (size_t)total);
    if (!map) {
        mb_free(&b);
        return false;
    }
    float merge2 = ss->merge ? ss->merge_dist * ss->merge_dist : -1.0f;
    for (int k = 0; k < rings; k++) {
        float a = angle * (float)k / (float)step_tot;
        float h = offset * (float)k / (float)step_tot;
        mat4 R = mat4_rot_axis(axis, a);
        for (uint32_t v = 0; v < nv; v++) {
            vec3 p = v3_sub(in->co[v], origin);
            vec3 radial = v3_sub(p, v3_scale(axis, v3_dot(p, axis)));
            if (k > 0 && v3_dot(radial, radial) < merge2 && fabsf(offset) <= FLT_EPSILON * 100.0f) { // on the axis
                map[(uint64_t)k * nv + v] = map[v];
                continue;
            }
            vec3 q = v3_add(v3_add(mat4_mul_dir(R, p), origin), v3_scale(axis, h));
            uint32_t o = mb_vert(&b, q);
            map[(uint64_t)k * nv + v] = o;
            mb_weights_copy(&b, o, in, v);
        }
    }
    uint8_t flag = ss->smooth ? MESH_FACE_SMOOTH : 0;
    // Each edge along its profile: loose edges as drawn, face edges as their first face goes around
    uint32_t (*dir)[2] = malloc(sizeof *dir * (nedges ? nedges : 1));
    uint32_t* le = in->edge_count ? mesh_loop_edges(in) : NULL;
    if (!dir) {
        free(map);
        free(le);
        mb_free(&b);
        return false;
    }
    for (uint32_t e = 0; e < in->edge_count; e++) dir[e][0] = in->edges[e][0], dir[e][1] = in->edges[e][1];
    if (le) {
        uint8_t* seen = calloc(in->edge_count, 1);
        for (uint32_t f = 0; seen && f < in->face_count; f++)
            for (uint32_t l = in->face_start[f]; l < in->face_start[f] + in->face_size[f]; l++) {
                uint32_t e = le[l];
                if (e >= in->edge_count || seen[e]) continue;
                seen[e] = 1;
                dir[e][0] = in->loops[l];
                dir[e][1] = in->loops[mesh_loop_next(in, f, l)];
            }
        free(seen);
    }
    for (uint32_t e = 0; e < in->loose_count; e++) dir[in->edge_count + e][0] = in->loose[e][0], dir[in->edge_count + e][1] = in->loose[e][1];
    free(le);
    // Loose profiles (chains and loops of edges) walked in one direction, from an end or from the lowest vertex
    if (in->loose_count) {
        uint32_t L0 = in->edge_count, nl = in->loose_count;
        uint32_t* deg = calloc(nv, sizeof *deg);
        uint32_t* adj = malloc(sizeof *adj * 2 * (size_t)nv); // up to two loose edges per vertex
        uint8_t* done = calloc(nl, 1);
        if (deg && adj && done) {
            for (uint32_t e = 0; e < nl; e++)
                for (int k = 0; k < 2; k++) {
                    uint32_t v = dir[L0 + e][k];
                    if (deg[v] < 2) adj[2 * v + deg[v]] = e;
                    deg[v]++;
                }
            for (int pass = 0; pass < 2; pass++)
                for (uint32_t s0 = 0; s0 < nv; s0++) {
                    if (deg[s0] == 0 || deg[s0] > 2 || (pass == 0 && deg[s0] != 1)) continue;
                    uint32_t v = s0;
                    for (;;) {
                        uint32_t next = UINT32_MAX;
                        for (uint32_t k = 0; k < deg[v] && k < 2; k++)
                            if (!done[adj[2 * v + k]]) next = adj[2 * v + k];
                        if (next == UINT32_MAX) break;
                        done[next] = 1;
                        uint32_t o = dir[L0 + next][0] == v ? dir[L0 + next][1] : dir[L0 + next][0];
                        dir[L0 + next][0] = v;
                        dir[L0 + next][1] = o;
                        v = o;
                        if (deg[v] > 2) break;
                    }
                }
        }
        free(deg);
        free(adj);
        free(done);
    }
    for (uint32_t e = 0; e < nedges; e++) {
        uint32_t a = dir[e][0], c = dir[e][1];
        for (int k = 0; k < step_tot; k++) {
            int k1 = (k + 1) % rings;
            uint32_t q[4] = { map[(uint64_t)k * nv + a], map[(uint64_t)k * nv + c], map[(uint64_t)k1 * nv + c],
                              map[(uint64_t)k1 * nv + a] };
            if (ss->flip) {
                uint32_t t = q[1];
                q[1] = q[3];
                q[3] = t;
            }
            uint32_t qq[4], m = 0;
            for (int i = 0; i < 4; i++)
                if (!m || qq[m - 1] != q[i]) qq[m++] = q[i];
            while (m > 1 && qq[m - 1] == qq[0]) m--;
            float uv[4][2] = { { (float)k / step_tot, 0 }, { (float)k / step_tot, 1 }, { (float)(k + 1) / step_tot, 1 },
                               { (float)(k + 1) / step_tot, 0 } };
            if (m >= 3) mb_face(&b, qq, (const float(*)[2])uv, m, 0, flag);
        }
    }
    free(dir);
    free(map);
    return mb_finish(&b, out);
}

// ---------------------------------------------------------------------------
// Triangulate
// ---------------------------------------------------------------------------

// Blender's quad beauty: the split with the larger sum of the triangles' area / perimeter (BLI_polyfill_beautify)
static float tri_quality(vec3 a, vec3 b, vec3 c) {
    float area = 0.5f * v3_len(v3_cross(v3_sub(b, a), v3_sub(c, a)));
    float per = v3_len(v3_sub(b, a)) + v3_len(v3_sub(c, b)) + v3_len(v3_sub(a, c));
    return per > 0.0f ? area / per : 0.0f;
}

bool mod_triangulate(const Mesh* in, Mesh* out, const TriangulateSettings* ts, bool keep_groups) {
    int minv = ts->min_vertices < 4 ? 4 : ts->min_vertices;
    bool any = false;
    for (uint32_t f = 0; f < in->face_count && !any; f++) any = (int)in->face_size[f] >= minv;
    if (!any) return false;
    MeshBuild b;
    mb_init(&b, in, keep_groups, in->vert_count, in->loop_count, in->loop_count * 3);
    uint32_t* map = malloc(sizeof *map * (in->vert_count ? in->vert_count : 1));
    if (!map) {
        mb_free(&b);
        return false;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        map[v] = mb_vert(&b, in->co[v]);
        mb_weights_copy(&b, map[v], in, v);
    }
    uint32_t tri_buf[3 * 254];
    vec3 pts_buf[256];
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f];
        uint16_t mat = in->face_mat ? in->face_mat[f] : 0;
        uint8_t fl = in->fflag ? in->fflag[f] : 0;
        if ((int)n < minv || n == 3 || n > 256) {
            face_remapped(&b, in, f, map, false, NULL, false, false, (const float[2]){ 0, 0 });
            continue;
        }
        uint32_t nt;
        if (n == 4) {
            vec3 p0 = in->co[in->loops[s]], p1 = in->co[in->loops[s + 1]], p2 = in->co[in->loops[s + 2]], p3 = in->co[in->loops[s + 3]];
            bool split13;
            switch (ts->quad_method) {
            case TRI_QUAD_FIXED: split13 = false; break;
            case TRI_QUAD_ALTERNATE: split13 = true; break;
            case TRI_QUAD_SHORTEST: {
                vec3 d1 = v3_sub(p0, p2), d2 = v3_sub(p1, p3);
                split13 = v3_dot(d2, d2) < v3_dot(d1, d1);
                break;
            }
            case TRI_QUAD_LONGEST: {
                vec3 d1 = v3_sub(p0, p2), d2 = v3_sub(p1, p3);
                split13 = v3_dot(d2, d2) > v3_dot(d1, d1);
                break;
            }
            default:
                split13 = tri_quality(p1, p2, p3) + tri_quality(p1, p3, p0) > tri_quality(p0, p1, p2) + tri_quality(p0, p2, p3);
                break;
            }
            uint32_t t0[6] = { 0, 1, 2, 0, 2, 3 }, t1[6] = { 0, 1, 3, 1, 2, 3 };
            memcpy(tri_buf, split13 ? t1 : t0, sizeof t0);
            nt = 2;
        } else {
            for (uint32_t i = 0; i < n; i++) pts_buf[i] = in->co[in->loops[s + i]];
            nt = mod_polyfill(pts_buf, n, tri_buf);
        }
        for (uint32_t t = 0; t < nt; t++) {
            uint32_t v[3];
            float uv[3][2];
            for (int k = 0; k < 3; k++) {
                uint32_t l = s + tri_buf[3 * t + k];
                v[k] = map[in->loops[l]];
                uv[k][0] = in->uv ? in->uv[l][0] : 0.0f;
                uv[k][1] = in->uv ? in->uv[l][1] : 0.0f;
            }
            mb_face(&b, v, (const float(*)[2])uv, 3, mat, fl);
        }
    }
    mb_edge_attrs_from(&b, in, map);
    for (uint32_t e = 0; e < in->loose_count; e++) mb_loose(&b, map[in->loose[e][0]], map[in->loose[e][1]]);
    free(map);
    return mb_finish(&b, out);
}

// ---------------------------------------------------------------------------
// Weld
// ---------------------------------------------------------------------------

bool mod_weld(const Mesh* in, Mesh* out, const WeldSettings* ws, bool keep_groups) {
    uint32_t nv = in->vert_count;
    if (!nv) return false;
    float dist = ws->distance > 0.0f ? ws->distance : 0.0f;
    uint32_t* dest = malloc(sizeof *dest * nv);
    if (!dest) return false;
    for (uint32_t v = 0; v < nv; v++) dest[v] = v;
    bool any = false;
    if (ws->mode == WELD_CONNECTED) {
        // Short edges collapse; two groups join when their centers are within the distance (a regular grid of short
        // edges becomes 2 x 2 blocks, as Blender's)
        vec3* csum = malloc(sizeof *csum * nv);
        uint32_t* ccnt = malloc(sizeof *ccnt * nv);
        if (!csum || !ccnt) {
            free(csum);
            free(ccnt);
            free(dest);
            return false;
        }
        for (uint32_t v = 0; v < nv; v++) csum[v] = in->co[v], ccnt[v] = 1;
        for (uint32_t e = 0; e < in->edge_count + (ws->loose_edges ? in->loose_count : 0); e++) {
            uint32_t a = e < in->edge_count ? in->edges[e][0] : in->loose[e - in->edge_count][0];
            uint32_t c = e < in->edge_count ? in->edges[e][1] : in->loose[e - in->edge_count][1];
            vec3 d = v3_sub(in->co[a], in->co[c]);
            if (v3_dot(d, d) > dist * dist) continue;
            uint32_t ra = uf_find(dest, a), rc = uf_find(dest, c);
            if (ra == rc) continue;
            vec3 ca = v3_scale(csum[ra], 1.0f / (float)ccnt[ra]), cc = v3_scale(csum[rc], 1.0f / (float)ccnt[rc]);
            vec3 dd = v3_sub(ca, cc);
            if (v3_dot(dd, dd) > dist * dist) continue;
            uint32_t lo = ra < rc ? ra : rc, hi = ra < rc ? rc : ra;
            dest[hi] = lo;
            csum[lo] = v3_add(csum[lo], csum[hi]);
            ccnt[lo] += ccnt[hi];
            any = true;
        }
        for (uint32_t v = 0; v < nv; v++) dest[v] = uf_find(dest, v);
        free(csum);
        free(ccnt);
    } else {
        // Each vertex in index order takes the free ones within the distance (Blender's kd-tree duplicates)
        float cell = dist > 1e-12f ? dist : 1e-12f;
        U64Map grid;
        uint32_t* next = malloc(sizeof *next * nv);
        if (!next || !u64_init(&grid, nv)) {
            free(next);
            free(dest);
            return false;
        }
#define CELL(c) ((int64_t)floorf((c) / cell))
#define GKEY(x, y, z) ((((uint64_t)(x) & 0x1fffff) << 42) | (((uint64_t)(y) & 0x1fffff) << 21) | ((uint64_t)(z) & 0x1fffff))
        for (uint32_t v = nv; v-- > 0;) { // lists in increasing index order
            bool found;
            uint32_t* head = u64_slot(&grid, GKEY(CELL(in->co[v].x), CELL(in->co[v].y), CELL(in->co[v].z)), &found);
            next[v] = found ? *head : UINT32_MAX;
            *head = v;
        }
        bool* taken = calloc(nv, sizeof *taken);
        for (uint32_t v = 0; taken && v < nv; v++) {
            if (taken[v]) continue;
            vec3 p = in->co[v];
            int64_t cx = CELL(p.x), cy = CELL(p.y), cz = CELL(p.z);
            for (int dx = -1; dx <= 1; dx++)
                for (int dy = -1; dy <= 1; dy++)
                    for (int dz = -1; dz <= 1; dz++) {
                        uint64_t key = GKEY(cx + dx, cy + dy, cz + dz);
                        uint32_t i = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 37) & grid.mask;
                        while (grid.k[i] != UINT64_MAX && grid.k[i] != key) i = (i + 1) & grid.mask;
                        if (grid.k[i] != key) continue;
                        for (uint32_t w = grid.v[i]; w != UINT32_MAX; w = next[w]) {
                            if (w <= v || taken[w]) continue;
                            vec3 d = v3_sub(in->co[w], p);
                            if (v3_dot(d, d) > dist * dist) continue;
                            taken[w] = true;
                            dest[w] = v;
                            any = true;
                        }
                    }
        }
#undef CELL
#undef GKEY
        free(taken);
        u64_free(&grid);
        free(next);
    }
    if (!any) {
        free(dest);
        return false;
    }
    // Merged positions: the mean of each group (the groups' weights are the first one's)
    vec3* sum = calloc(nv, sizeof *sum);
    uint32_t* cnt = calloc(nv, sizeof *cnt);
    uint32_t* map = malloc(sizeof *map * nv);
    MeshBuild b;
    mb_init(&b, in, keep_groups, nv, in->face_count, in->loop_count);
    if (!sum || !cnt || !map) {
        free(sum);
        free(cnt);
        free(map);
        free(dest);
        mb_free(&b);
        return false;
    }
    for (uint32_t v = 0; v < nv; v++) {
        sum[dest[v]] = v3_add(sum[dest[v]], in->co[v]);
        cnt[dest[v]]++;
    }
    for (uint32_t v = 0; v < nv; v++) {
        if (dest[v] != v) continue;
        map[v] = mb_vert(&b, v3_scale(sum[v], 1.0f / (float)cnt[v]));
        mb_weights_copy(&b, map[v], in, v);
    }
    for (uint32_t v = 0; v < nv; v++) map[v] = map[dest[v]];
    U64Map faces;
    bool use_set = u64_init(&faces, in->face_count + 16);
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t before = b.nf;
        face_remapped(&b, in, f, map, false, NULL, false, false, (const float[2]){ 0, 0 });
        if (!use_set || b.nf == before) continue;
        bool found;
        uint32_t* slot = u64_slot(&faces, face_set_hash(&b.loops[b.fstart[b.nf - 1]], b.fsize[b.nf - 1]), &found);
        if (found) { // a face over the same vertices as an earlier one leaves (Blender's weld doubles)
            b.nl -= b.fsize[b.nf - 1];
            b.nf--;
        } else {
            *slot = f;
        }
    }
    if (use_set) u64_free(&faces);
    mb_edge_attrs_from(&b, in, map);
    for (uint32_t e = 0; e < in->loose_count; e++) mb_loose(&b, map[in->loose[e][0]], map[in->loose[e][1]]);
    free(sum);
    free(cnt);
    free(map);
    free(dest);
    return mb_finish(&b, out);
}

// ---------------------------------------------------------------------------
// Displace (without a texture: every vertex moves (1 - mid level) * strength)
// ---------------------------------------------------------------------------

bool mod_displace(const Mesh* in, Mesh* out, const DisplaceSettings* ds, mat4 world, bool keep_groups) {
    float delta = (1.0f - ds->mid_level) * ds->strength;
    if (delta == 0.0f || !in->vert_count) return false;
    int g = ds->vgroup[0] ? mesh_vgroup_find(in, ds->vgroup) : -1;
    if (ds->vgroup[0] && g < 0) return false; // Blender: a missing group displaces nothing
    vec3* vn = ds->direction == DISP_NORMAL ? mod_vertex_normals(in) : NULL;
    if (ds->direction == DISP_NORMAL && !vn) return false;
    vec3 dir = v3(0, 0, 0);
    if (ds->direction != DISP_NORMAL) {
        v3_set(&dir, ds->direction, 1.0f);
        if (ds->global) { // a world axis in the object's space (Blender's world_to_object transposed)
            mat4 inv;
            if (mat4_inverse(world, &inv)) dir = mat4_mul_dir(inv, dir);
        }
    }
    if (!mod_deform_begin(out, in)) {
        free(vn);
        return false;
    }
    if (!keep_groups) {
        for (int k = 0; k < out->vgroup_count; k++) free(out->vgroups[k].w);
        free(out->vgroups);
        out->vgroups = NULL;
        out->vgroup_count = out->vgroup_cap = 0;
    }
    for (uint32_t v = 0; v < in->vert_count; v++) {
        float w = g >= 0 ? in->vgroups[g].w[v] : 1.0f;
        if (g >= 0 && ds->invert_vgroup) w = 1.0f - w;
        vec3 d = vn ? vn[v] : dir;
        out->co[v] = v3_add(in->co[v], v3_scale(d, delta * w));
    }
    free(vn);
    return mod_deform_end(out, true);
}

// ---------------------------------------------------------------------------
// Edge Split (Blender's MOD_edgesplit.cc: the edges are tagged, then BM_mesh_edgesplit)
// ---------------------------------------------------------------------------

static vec3 face_normal_newell(const Mesh* m, uint32_t f) {
    uint32_t s = m->face_start[f], n = m->face_size[f];
    vec3 no = v3(0, 0, 0);
    for (uint32_t i = 0; i < n; i++) {
        vec3 a = m->co[m->loops[s + i]], c = m->co[m->loops[s + (i + 1) % n]];
        no.x += (a.y - c.y) * (a.z + c.z);
        no.y += (a.z - c.z) * (a.x + c.x);
        no.z += (a.x - c.x) * (a.y + c.y);
    }
    float l = sqrtf(v3_dot(no, no));
    return l > 0.0f ? v3_scale(no, 1.0f / l) : v3(0, 0, 0);
}

static uint32_t esplit_find(uint32_t* p, uint32_t x) {
    while (p[x] != x) x = p[x] = p[p[x]];
    return x;
}

bool mod_edge_split(const Mesh* in, Mesh* out, const EdgeSplitSettings* es, bool keep_groups) {
    if (!in->face_count || (!es->use_angle && !es->use_sharp)) return false;
    EdgeFaces t;
    if (!mod_edge_faces(in, &t)) return false;
    uint32_t ne = in->edge_count, nl = in->loop_count, nv = in->vert_count;
    uint8_t* tag = calloc(ne ? ne : 1, 1);
    uint32_t* uf = malloc(sizeof *uf * (nl ? nl : 1));
    uint32_t* vmap = malloc(sizeof *vmap * (nl ? nl : 1));   // per corner: its output vertex
    uint32_t* first = malloc(sizeof *first * (nv ? nv : 1)); // per vertex: the root of its first region
    if (!tag || !uf || !vmap || !first) {
        free(tag), free(uf), free(vmap), free(first);
        mod_edge_faces_free(&t);
        return false;
    }
    bool do_angle = es->use_angle && es->angle < TL_PI;
    bool split_all = do_angle && es->angle < 1.1920929e-7f;
    float thresh = cosf(es->angle + 0.000000175f);
    bool any = false;
    for (uint32_t e = 0; e < ne; e++) {
        bool tg = false;
        if (do_angle && t.uses[e] >= 2) // 3+ faces: always; else the angle of the two
            tg = t.uses[e] > 2 || split_all ||
                 v3_dot(face_normal_newell(in, t.ef[e][0]), face_normal_newell(in, t.ef[e][1])) < thresh;
        if (es->use_sharp && t.uses[e] >= 1 && in->eflag && (in->eflag[e] & MESH_EDGE_SHARP)) tg = true;
        tag[e] = tg;
        any |= tg;
    }
    if (!any) {
        free(tag), free(uf), free(vmap), free(first);
        mod_edge_faces_free(&t);
        return false;
    }
    // The corners around each vertex join across the edges that stay: each joined region is one vertex
    for (uint32_t l = 0; l < nl; l++) uf[l] = l;
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f];
        for (uint32_t i = 0; i < n; i++) {
            uint32_t l = s + i, ln = s + (i + 1) % n, e = t.loop_edge[l];
            if (e >= ne || tag[e] || t.uses[e] < 2) continue;
            uint32_t g = t.ef[e][0] == f ? t.ef[e][1] : t.ef[e][0];
            if (g == UINT32_MAX || g == f) continue;
            uint32_t a = in->loops[l], c = in->loops[ln];
            uint32_t gs = in->face_start[g], gn = in->face_size[g];
            for (uint32_t j = 0; j < gn; j++) { // the other face's corners at the edge's two vertices
                uint32_t gl = gs + j, gv = in->loops[gl];
                uint32_t r1, r2;
                if (gv == a) r1 = esplit_find(uf, gl), r2 = esplit_find(uf, l);
                else if (gv == c) r1 = esplit_find(uf, gl), r2 = esplit_find(uf, ln);
                else continue;
                if (r1 != r2) uf[r1 > r2 ? r1 : r2] = r1 < r2 ? r1 : r2;
            }
        }
    }
    MeshBuild b;
    mb_init(&b, in, keep_groups, nv + nv / 4, in->face_count, nl);
    for (uint32_t v = 0; v < nv; v++) {
        first[v] = UINT32_MAX;
        uint32_t o = mb_vert(&b, in->co[v]); // the vertices keep their indices, the split copies come after
        mb_weights_copy(&b, o, in, v);
    }
    for (uint32_t l = 0; l < nl; l++) {
        uint32_t v = in->loops[l], r = esplit_find(uf, l);
        if (first[v] == UINT32_MAX) first[v] = r;
        if (r == first[v]) vmap[l] = v;
        else if (r == l) {
            vmap[l] = mb_vert(&b, in->co[v]);
            mb_weights_copy(&b, vmap[l], in, v);
        } else {
            vmap[l] = vmap[r]; // the region's root comes first in loop order
        }
    }
    uint32_t vs[256];
    float uv[256][2];
    for (uint32_t f = 0; f < in->face_count; f++) {
        uint32_t s = in->face_start[f], n = in->face_size[f];
        uint32_t* v = n <= 256 ? vs : malloc(sizeof *v * n);
        float (*u)[2] = n <= 256 ? uv : malloc(sizeof *u * n);
        if (!v || !u) {
            if (v != vs) free(v);
            if (u != uv) free(u);
            b.failed = true;
            break;
        }
        for (uint32_t i = 0; i < n; i++) {
            v[i] = vmap[s + i];
            u[i][0] = in->uv ? in->uv[s + i][0] : 0.0f;
            u[i][1] = in->uv ? in->uv[s + i][1] : 0.0f;
        }
        mb_face(&b, v, (const float(*)[2])u, n, in->face_mat ? in->face_mat[f] : 0, in->fflag ? in->fflag[f] : 0);
        for (uint32_t i = 0; i < n; i++) { // the edge attributes on the new pairs
            uint32_t e = t.loop_edge[s + i];
            if (e >= ne) continue;
            mb_edge_attr(&b, v[i], v[(i + 1) % n], in->eflag ? in->eflag[e] : 0, in->ecrease ? in->ecrease[e] : 0.0f,
                         in->ebweight ? in->ebweight[e] : 0.0f);
        }
        if (v != vs) free(v);
        if (u != uv) free(u);
    }
    for (uint32_t k = 0; k < in->loose_count; k++) mb_loose(&b, in->loose[k][0], in->loose[k][1]);
    free(tag), free(uf), free(vmap), free(first);
    mod_edge_faces_free(&t);
    return mb_finish(&b, out);
}

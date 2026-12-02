// The rig physics' frame cache and its collider meshes (a BVH over the triangles, refitted over the motion of each
// frame, with per-triangle masks of the chains that ignore them).
#include <float.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "rigphys_internal.h"

// --- Frame cache -------------------------------------------------------------------------------------------------------

void rpc_init(RpCache* c, int start, int nfloat) {
    rpc_free(c);
    c->start = start;
    c->nfloat = nfloat;
}

void rpc_free(RpCache* c) {
    for (int i = 0; i < c->count; i++) free(c->f[i].st);
    free(c->f);
    memset(c, 0, sizeof *c);
}

const RpFrame* rpc_at_c(const RpCache* c, int frame) {
    int i = frame - c->start;
    return i >= 0 && i < c->count && c->f[i].st ? &c->f[i] : NULL;
}

RpFrame* rpc_at(RpCache* c, int frame) {
    int i = frame - c->start;
    if (i < 0 || i > 1000000) return NULL;
    if (i >= c->count) {
        int cap = i + 1 > c->count * 2 ? i + 1 : c->count * 2;
        RpFrame* nf = realloc(c->f, sizeof *nf * (size_t)cap);
        if (!nf) return NULL;
        memset(nf + c->count, 0, sizeof *nf * (size_t)(cap - c->count));
        c->f = nf;
        c->count = cap;
    }
    return &c->f[i];
}

bool rpc_store(RpCache* c, int frame, uint64_t hash, const float* st) {
    RpFrame* f = rpc_at(c, frame);
    if (!f) return false;
    if (!f->st) {
        f->st = malloc(sizeof(float) * (size_t)(c->nfloat > 0 ? c->nfloat : 1));
        if (!f->st) return false;
    }
    if (c->nfloat > 0) memcpy(f->st, st, sizeof(float) * (size_t)c->nfloat);
    f->hash = hash;
    f->baked = c->baked;
    return true;
}

void rpc_truncate(RpCache* c, int frame) {
    if (c->baked) return;
    for (int i = frame - c->start < 0 ? 0 : frame - c->start; i < c->count; i++) {
        free(c->f[i].st);
        c->f[i].st = NULL;
    }
}

int rpc_last_contiguous(const RpCache* c) {
    int i = 0;
    while (i < c->count && c->f[i].st) i++;
    return c->start + i - 1;
}

int rpc_frames(const RpCache* c) {
    int n = 0;
    for (int i = 0; i < c->count; i++) n += c->f[i].st != NULL;
    return n;
}

size_t rpc_memory(const RpCache* c) { return (size_t)rpc_frames(c) * sizeof(float) * (size_t)(c->nfloat > 0 ? c->nfloat : 1); }

// --- Collider BVH ------------------------------------------------------------------------------------------------------

void rpcol_free(RpCollider* c) {
    free(c->tri);
    free(c->mask);
    free(c->order);
    free(c->node);
    free(c->p0);
    free(c->p1);
    skin_tables_free(&c->skin);
    memset(c, 0, sizeof *c);
}

// Iterative build: children always get two consecutive slots after their parent (the refit walks backwards).
bool rpcol_build(RpCollider* c) {
    free(c->order);
    free(c->node);
    c->order = NULL;
    c->node = NULL;
    c->nnode = 0;
    if (!c->nt) return true;
    c->order = malloc(sizeof *c->order * c->nt);
    c->node = malloc(sizeof *c->node * (size_t)(2 * c->nt + 1));
    vec3* cen = malloc(sizeof *cen * c->nt);
    uint32_t* stack = malloc(sizeof *stack * (size_t)(3 * 128));
    if (!c->order || !c->node || !cen || !stack) {
        free(cen);
        free(stack);
        return false;
    }
    for (uint32_t t = 0; t < c->nt; t++) {
        c->order[t] = t;
        const uint32_t* v = &c->tri[3 * t];
        cen[t] = v3_scale(v3_add(v3_add(c->p1[v[0]], c->p1[v[1]]), c->p1[v[2]]), 1.0f / 3.0f);
    }
    // stack of (node, first, count)
    int sp = 0;
    c->nnode = 1;
    stack[0] = 0, stack[1] = 0, stack[2] = c->nt;
    sp = 1;
    while (sp > 0) {
        sp--;
        uint32_t ni = stack[3 * sp], first = stack[3 * sp + 1], count = stack[3 * sp + 2];
        RpNode* n = &c->node[ni];
        uint64_t skip = ~0ull;
        vec3 lo = v3(FLT_MAX, FLT_MAX, FLT_MAX), hi = v3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
        for (uint32_t k = first; k < first + count; k++) {
            lo = v3_min(lo, cen[c->order[k]]);
            hi = v3_max(hi, cen[c->order[k]]);
            skip &= c->mask[c->order[k]];
        }
        n->skip = skip;
        if (count <= 4 || sp >= 126) {
            n->left = (int)first;
            n->count = (int)count;
            continue;
        }
        vec3 ext = v3_sub(hi, lo);
        int axis = ext.y > ext.x ? 1 : 0;
        if (ext.z > v3_get(ext, axis)) axis = 2;
        // split at the middle of the centroids' extent (a plain partition: no degenerate loops); half and half when
        // everything falls on one side
        float split = (v3_get(lo, axis) + v3_get(hi, axis)) * 0.5f;
        uint32_t i = first, j = first + count;
        while (i < j) {
            if (v3_get(cen[c->order[i]], axis) < split) i++;
            else {
                j--;
                uint32_t t = c->order[i];
                c->order[i] = c->order[j];
                c->order[j] = t;
            }
        }
        uint32_t mid = i;
        if (mid == first || mid == first + count) mid = first + count / 2;
        int left = c->nnode;
        c->nnode += 2;
        n->left = left;
        n->count = 0;
        stack[3 * sp] = (uint32_t)left, stack[3 * sp + 1] = first, stack[3 * sp + 2] = mid - first;
        sp++;
        stack[3 * sp] = (uint32_t)left + 1, stack[3 * sp + 1] = mid, stack[3 * sp + 2] = first + count - mid;
        sp++;
    }
    free(cen);
    free(stack);
    rpcol_refit(c);
    return true;
}

void rpcol_refit(RpCollider* c) {
    const vec3* p0 = c->have_prev ? c->p0 : c->p1;
    for (int i = c->nnode - 1; i >= 0; i--) {
        RpNode* n = &c->node[i];
        if (n->count) {
            float lo[3] = { FLT_MAX, FLT_MAX, FLT_MAX }, hi[3] = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
            for (int k = n->left; k < n->left + n->count; k++) {
                const uint32_t* v = &c->tri[3 * c->order[k]];
                for (int j = 0; j < 3; j++) {
                    const vec3 a = p0[v[j]], b = c->p1[v[j]];
                    for (int ax = 0; ax < 3; ax++) {
                        float x = v3_get(a, ax), y = v3_get(b, ax);
                        float mn = x < y ? x : y, mx = x < y ? y : x;
                        if (mn < lo[ax]) lo[ax] = mn;
                        if (mx > hi[ax]) hi[ax] = mx;
                    }
                }
            }
            memcpy(n->lo, lo, sizeof lo);
            memcpy(n->hi, hi, sizeof hi);
        } else {
            const RpNode* a = &c->node[n->left];
            const RpNode* b = &c->node[n->left + 1];
            for (int ax = 0; ax < 3; ax++) {
                n->lo[ax] = a->lo[ax] < b->lo[ax] ? a->lo[ax] : b->lo[ax];
                n->hi[ax] = a->hi[ax] > b->hi[ax] ? a->hi[ax] : b->hi[ax];
            }
        }
    }
}

// Ericson's closest point on a triangle
static vec3 closest_on_tri(vec3 p, vec3 a, vec3 b, vec3 c) {
    vec3 ab = v3_sub(b, a), ac = v3_sub(c, a), ap = v3_sub(p, a);
    float d1 = v3_dot(ab, ap), d2 = v3_dot(ac, ap);
    if (d1 <= 0 && d2 <= 0) return a;
    vec3 bp = v3_sub(p, b);
    float d3 = v3_dot(ab, bp), d4 = v3_dot(ac, bp);
    if (d3 >= 0 && d4 <= d3) return b;
    float vc = d1 * d4 - d3 * d2;
    if (vc <= 0 && d1 >= 0 && d3 <= 0) return v3_add(a, v3_scale(ab, d1 / (d1 - d3)));
    vec3 cp = v3_sub(p, c);
    float d5 = v3_dot(ab, cp), d6 = v3_dot(ac, cp);
    if (d6 >= 0 && d5 <= d6) return c;
    float vb = d5 * d2 - d1 * d6;
    if (vb <= 0 && d2 >= 0 && d6 <= 0) return v3_add(a, v3_scale(ac, d2 / (d2 - d6)));
    float va = d3 * d6 - d5 * d4;
    if (va <= 0 && (d4 - d3) >= 0 && (d5 - d6) >= 0)
        return v3_add(b, v3_scale(v3_sub(c, b), (d4 - d3) / ((d4 - d3) + (d5 - d6))));
    float den = 1.0f / (va + vb + vc), v = vb * den, w = vc * den;
    return v3_add(a, v3_add(v3_scale(ab, v), v3_scale(ac, w)));
}

static float box_dist2(const RpNode* n, vec3 p) {
    float d = 0;
    for (int ax = 0; ax < 3; ax++) {
        float x = v3_get(p, ax);
        if (x < n->lo[ax]) d += (n->lo[ax] - x) * (n->lo[ax] - x);
        else if (x > n->hi[ax]) d += (x - n->hi[ax]) * (x - n->hi[ax]);
    }
    return d;
}

bool rpcol_closest(const RpCollider* c, vec3 p, float maxd, uint64_t gbit, float t, vec3* q, vec3* nrm, float* dist) {
    if (!c->nnode) return false;
    const vec3* p0 = c->have_prev ? c->p0 : c->p1;
    float best = maxd * maxd;
    bool found = false;
    int stack[128];
    int sp = 0;
    stack[sp++] = 0;
    while (sp > 0) {
        const RpNode* n = &c->node[stack[--sp]];
        if (n->skip & gbit) continue;
        if (box_dist2(n, p) >= best) continue;
        if (!n->count) {
            if (sp + 2 > 128) continue;
            // nearer child last (popped first)
            const RpNode* a = &c->node[n->left];
            const RpNode* b = &c->node[n->left + 1];
            if (box_dist2(a, p) < box_dist2(b, p)) {
                stack[sp++] = n->left + 1;
                stack[sp++] = n->left;
            } else {
                stack[sp++] = n->left;
                stack[sp++] = n->left + 1;
            }
            continue;
        }
        for (int k = n->left; k < n->left + n->count; k++) {
            uint32_t tr = c->order[k];
            if (c->mask[tr] & gbit) continue;
            const uint32_t* v = &c->tri[3 * tr];
            vec3 a = v3_add(p0[v[0]], v3_scale(v3_sub(c->p1[v[0]], p0[v[0]]), t));
            vec3 b = v3_add(p0[v[1]], v3_scale(v3_sub(c->p1[v[1]], p0[v[1]]), t));
            vec3 cc = v3_add(p0[v[2]], v3_scale(v3_sub(c->p1[v[2]], p0[v[2]]), t));
            vec3 x = closest_on_tri(p, a, b, cc);
            vec3 d = v3_sub(p, x);
            float d2 = v3_dot(d, d);
            if (d2 < best) {
                vec3 fn = v3_cross(v3_sub(b, a), v3_sub(cc, a));
                float fl = v3_len(fn);
                if (fl < 1e-20f) continue;
                best = d2;
                found = true;
                *q = x;
                *nrm = v3_scale(fn, 1.0f / fl);
            }
        }
    }
    if (found) *dist = sqrtf(best);
    return found;
}

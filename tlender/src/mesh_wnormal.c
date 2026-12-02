// Weighted Normal: Blender's modifier (MOD_weighted_normal) on the mesh's corner normals, as mesh.h describes.
#include "mesh.h"
#include "mesh_attr.h"
#include "platform.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void mesh_wnormal_defaults(MeshWeightedNormal* wn) {
    memset(wn, 0, sizeof *wn);
    wn->mode = MESH_WN_FACE_AREA;
    wn->weight = 50;
    wn->thresh = 0.01f;
}

void mesh_set_wnormal(Mesh* m, const MeshWeightedNormal* wn) {
    m->wn = *wn;
    if (m->wn.weight < 1) m->wn.weight = 1;
    if (m->wn.weight > 100) m->wn.weight = 100;
    if (!(m->wn.thresh >= 0.0f)) m->wn.thresh = 0.0f;
    if (m->wn.thresh > 10.0f) m->wn.thresh = 10.0f;
    if (m->wn.mode > MESH_WN_FACE_AREA_ANGLE) m->wn.mode = MESH_WN_FACE_AREA;
    m->shade_revision++;
    mesh_update_positions(m);
}

void mesh_set_face_strength(Mesh* m, uint32_t f, MeshFaceStrength s) {
    if (f >= m->face_count) return;
    if (!m->fflag) {
        m->fflag = calloc(m->face_cap ? m->face_cap : 1, 1);
        if (!m->fflag) return;
    }
    uint32_t b = s == MESH_STRENGTH_WEAK ? 1u : (s == MESH_STRENGTH_STRONG ? 2u : 0u);
    m->fflag[f] = (uint8_t)((m->fflag[f] & ~MESH_FACE_STRENGTH_MASK) | (b << MESH_FACE_STRENGTH_SHIFT));
}

uint32_t mesh_set_face_strength_selected(Mesh* m, MeshFaceStrength s) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        if (!mesh_face_selected(m, f) || mesh_face_strength(m, f) == s) continue;
        mesh_set_face_strength(m, f, s);
        n++;
    }
    if (n) {
        m->shade_revision++;
        if (m->wn.on && m->wn.face_influence) mesh_update_positions(m);
    }
    return n;
}

// Blender's angle_normalized_v3v3 (precise near 0 and pi).
static float angle_normalized(vec3 a, vec3 b) {
    if (v3_dot(a, b) >= 0.0f) return 2.0f * asinf(fminf(v3_len(v3_sub(a, b)) * 0.5f, 1.0f));
    return TL_PI - 2.0f * asinf(fminf(v3_len(v3_add(a, b)) * 0.5f, 1.0f));
}

// The weighted normal of every item (a vertex, or with Keep Sharp a fan or a flat face's corner) is a sum over its
// corners in Blender's order: the values from the largest down, ties by index (the face's in Face Area mode, the
// corner's otherwise). That is the global order Blender sorts all pairs into, restricted to the item, so each item is
// computed on its own (in parallel) from its corners sorted locally.
#define WN_CHUNK 4096
#define WN_PARALLEL 16384

typedef struct WnJob {
    Mesh* m;
    const vec3* fn;      // face normals
    vec3* fn_own;        // computed here when none were given
    float* val;          // per corner: its value
    uint32_t* tie;       // per corner: the index that breaks ties
    uint32_t* rv;        // per corner: its render vertex
    uint32_t* face_of;   // per corner: its face
    uint32_t* istart;    // CSR item -> corners
    uint32_t* icorner;
    uint32_t nitems;
    float weight, thresh;
    bool influence;
} WnJob;

static void wn_faces(void* arg, int c) {
    WnJob* j = arg;
    const Mesh* m = j->m;
    uint32_t f1 = (uint32_t)(c + 1) * WN_CHUNK;
    if (f1 > m->face_count) f1 = m->face_count;
    for (uint32_t f = (uint32_t)c * WN_CHUNK; f < f1; f++) {
        uint32_t s = m->face_start[f], n = m->face_size[f];
        vec3 nn = v3(0, 0, 0);
        for (uint32_t i = 0; i < n; i++) { // Newell: the normal's length is twice the area
            vec3 a = m->co[m->loops[s + i]], b = m->co[m->loops[s + (i + 1) % n]];
            nn.x += (a.y - b.y) * (a.z + b.z);
            nn.y += (a.z - b.z) * (a.x + b.x);
            nn.z += (a.x - b.x) * (a.y + b.y);
        }
        float area = 0.5f * v3_len(nn);
        if (j->fn_own) j->fn_own[f] = v3_norm(nn);
        for (uint32_t i = 0; i < n; i++) j->face_of[s + i] = f;
        if (m->wn.mode == MESH_WN_FACE_AREA) {
            for (uint32_t i = 0; i < n; i++) j->val[s + i] = area, j->tie[s + i] = f;
            continue;
        }
        // Corner angles as Blender's face_angles_calc: pi minus the angle between the incoming and outgoing edges
        vec3 prev = v3_norm(v3_sub(m->co[m->loops[s + (n - 2) % n]], m->co[m->loops[s + n - 1]]));
        for (uint32_t i = 0, at = n - 1; i < n; at = i, i++) {
            vec3 next = v3_norm(v3_sub(m->co[m->loops[s + at]], m->co[m->loops[s + i]]));
            float ang = TL_PI - angle_normalized(prev, next);
            j->val[s + at] = m->wn.mode == MESH_WN_FACE_AREA_ANGLE ? area * ang : ang;
            j->tie[s + at] = s + at;
            prev = next;
        }
    }
}

static void wn_items(void* arg, int c) {
    WnJob* j = arg;
    Mesh* m = j->m;
    uint32_t buf[64];
    uint32_t i1 = (uint32_t)(c + 1) * WN_CHUNK;
    if (i1 > j->nitems) i1 = j->nitems;
    for (uint32_t it = (uint32_t)c * WN_CHUNK; it < i1; it++) {
        uint32_t k0 = j->istart[it], n = j->istart[it + 1] - k0;
        if (!n) continue;
        uint32_t* order = n <= 64 ? buf : malloc(sizeof *order * n);
        if (!order) continue;
        for (uint32_t k = 0; k < n; k++) { // insertion sort: largest value first, ties by index
            uint32_t l = j->icorner[k0 + k], q = k;
            while (q > 0) {
                uint32_t p = order[q - 1];
                if (j->val[p] > j->val[l] || (j->val[p] == j->val[l] && j->tie[p] <= j->tie[l])) break;
                order[q] = p;
                q--;
            }
            order[q] = l;
        }
        vec3 normal = v3(0, 0, 0);
        float cur = 0.0f;
        int loops = 0, strength = MESH_STRENGTH_WEAK;
        for (uint32_t k = 0; k < n; k++) {
            uint32_t l = order[k], f = j->face_of[l];
            float v = j->val[l];
            if (j->influence) {
                int fs = (int)mesh_face_strength(m, f);
                if (fs > strength) { // a stronger face: what came before does not count
                    strength = fs;
                    cur = 0.0f;
                    loops = 0;
                    normal = v3(0, 0, 0);
                } else if (fs < strength) {
                    continue;
                }
            }
            if (fabsf(cur - v) > j->thresh) { // a new value: one more division by the weight
                loops++;
                cur = v;
            }
            normal = v3_add(normal, v3_scale(j->fn[f], v / powf(j->weight, (float)loops)));
        }
        float len = v3_len(normal);
        if (len >= 1e-6f) { // vanishing: the corners keep the normal they have
            normal = v3_scale(normal, 1.0f / len);
            for (uint32_t k = 0; k < n; k++) {
                float* dst = m->rverts[j->rv[order[k]]].nrm;
                dst[0] = normal.x;
                dst[1] = normal.y;
                dst[2] = normal.z;
            }
        }
        if (order != buf) free(order);
    }
}

void mesh_wnormal_apply(Mesh* m, const vec3* fn_in) {
    if (!m->wn.on || !m->face_count || !m->loop_count || m->rvert_count != m->loop_count) return;
    const MeshWeightedNormal* wn = &m->wn;
    // Keep Sharp: an item per smooth fan and per flat corner; all flat faces: nothing changes
    bool keep_sharp = wn->keep_sharp;
    if (keep_sharp && (m->normals_domain == MESH_NORMALS_FACE || !m->corner_fan)) return;
    uint32_t F = m->face_count, L = m->loop_count;
    WnJob j = { 0 };
    j.m = m;
    j.fn_own = fn_in ? NULL : malloc(sizeof *j.fn_own * F);
    j.fn = fn_in ? fn_in : j.fn_own;
    j.val = malloc(sizeof *j.val * L);
    j.tie = malloc(sizeof *j.tie * L);
    j.rv = malloc(sizeof *j.rv * L);
    j.face_of = malloc(sizeof *j.face_of * L);
    j.nitems = keep_sharp ? m->fan_count + L : m->vert_count;
    j.istart = calloc((size_t)j.nitems + 1, sizeof *j.istart);
    uint32_t* item = malloc(sizeof *item * L);
    j.icorner = malloc(sizeof *j.icorner * L);
    uint32_t* at = malloc(sizeof *at * ((size_t)j.nitems + 1));
    if (!j.fn || !j.val || !j.tie || !j.rv || !j.face_of || !j.istart || !item || !j.icorner || !at) {
        fprintf(stderr, "[Tlender] sem memória\n");
        abort();
    }
    bool par = F + m->vert_count > WN_PARALLEL;
    int fchunks = (int)((F + WN_CHUNK - 1) / WN_CHUNK);
    if (par) tl_parallel_for(fchunks, wn_faces, &j);
    else for (int c = 0; c < fchunks; c++) wn_faces(&j, c);
    // Each corner's render vertex (the corners in face order) and the corners of each item (CSR)
    for (uint32_t f = 0, base = 0; f < F; base += m->face_size[f], f++)
        for (uint32_t i = 0; i < m->face_size[f]; i++) j.rv[m->face_start[f] + i] = base + i;
    for (uint32_t l = 0; l < L; l++) {
        item[l] = !keep_sharp ? m->loops[l] : (m->corner_fan[l] != UINT32_MAX ? m->corner_fan[l] : m->fan_count + l);
        j.istart[item[l] + 1]++;
    }
    for (uint32_t it = 0; it < j.nitems; it++) j.istart[it + 1] += j.istart[it];
    memcpy(at, j.istart, sizeof *at * j.nitems);
    for (uint32_t l = 0; l < L; l++) j.icorner[at[item[l]]++] = l;
    free(at);
    free(item);
    // Blender's weight: 50 = 1 (plain weighting); above it grows fast; 100 and 1 are the extremes
    j.weight = (float)wn->weight / 50.0f;
    if (wn->weight == 100) j.weight = 32767.0f;
    else if (wn->weight == 1) j.weight = 1.0f / 32767.0f;
    else if ((j.weight - 1.0f) * 25.0f > 1.0f) j.weight = (j.weight - 1.0f) * 25.0f;
    j.thresh = wn->thresh;
    j.influence = wn->face_influence && m->fflag;
    int ichunks = (int)((j.nitems + WN_CHUNK - 1) / WN_CHUNK);
    if (par) tl_parallel_for(ichunks, wn_items, &j);
    else for (int c = 0; c < ichunks; c++) wn_items(&j, c);
    free(j.fn_own);
    free(j.val);
    free(j.tie);
    free(j.rv);
    free(j.face_of);
    free(j.istart);
    free(j.icorner);
}

// ---------------------------------------------------------------------------
// Blender's custom normals (mesh_normals.cc: the corner fans walked as split_loop_nor_fan_do, lnor_space_define,
// BKE_lnor_space_custom_data_to_normal)
// ---------------------------------------------------------------------------

typedef struct LnorSpace {
    vec3 lnor, ref, ortho;
    float alpha, beta; // ref_alpha, ref_beta (0, 0: invalid, the automatic normal stays)
} LnorSpace;

#define LNOR_TRIGO_THRESHOLD (1.0f - 1e-4f)
#define TL_PI_F 3.14159265358979f

static float cn_saacos(float f) { return f <= -1.0f ? TL_PI_F : f >= 1.0f ? 0.0f : acosf(f); }

static vec3 cn_norm(vec3 v) {
    float l = sqrtf(v3_dot(v, v));
    return l > 1e-35f ? v3_scale(v, 1.0f / l) : v;
}

static void lnor_space_define(LnorSpace* sp, vec3 lnor, vec3 vec_ref, vec3 vec_other, const vec3* edges, int nedges) {
    float dtp_ref = v3_dot(vec_ref, lnor), dtp_other = v3_dot(vec_other, lnor);
    sp->lnor = lnor;
    if (fabsf(dtp_ref) >= LNOR_TRIGO_THRESHOLD || fabsf(dtp_other) >= LNOR_TRIGO_THRESHOLD) {
        sp->alpha = sp->beta = 0.0f;
        return;
    }
    if (nedges > 0) {
        float a = 0.0f;
        for (int i = 0; i < nedges; i++) a += cn_saacos(v3_dot(edges[i], lnor));
        sp->alpha = a / (float)nedges;
    } else {
        sp->alpha = (cn_saacos(dtp_ref) + cn_saacos(dtp_other)) / 2.0f;
    }
    sp->ref = cn_norm(v3_sub(vec_ref, v3_scale(lnor, dtp_ref)));
    sp->ortho = cn_norm(v3_cross(lnor, sp->ref));
    vec_other = cn_norm(v3_sub(vec_other, v3_scale(lnor, dtp_other)));
    float dtp = v3_dot(sp->ref, vec_other);
    if (dtp < LNOR_TRIGO_THRESHOLD) {
        float beta = cn_saacos(dtp);
        sp->beta = v3_dot(sp->ortho, vec_other) < 0.0f ? 2.0f * TL_PI_F - beta : beta;
    } else {
        sp->beta = 2.0f * TL_PI_F;
    }
}

static vec3 lnor_custom(const LnorSpace* sp, float c0, float c1) {
    if (c0 == 0.0f || sp->alpha == 0.0f || sp->beta == 0.0f) return sp->lnor;
    const float pi2 = 2.0f * TL_PI_F;
    float af = c0 / 32767.0f, bf = c1 / 32767.0f; // unit_short_to_float
    float alpha = (af > 0.0f ? sp->alpha : pi2 - sp->alpha) * af;
    vec3 r = v3_scale(sp->lnor, cosf(alpha));
    if (bf == 0.0f) return v3_add(r, v3_scale(sp->ref, sinf(alpha)));
    float sa = sinf(alpha), beta = (bf > 0.0f ? sp->beta : pi2 - sp->beta) * bf;
    r = v3_add(r, v3_scale(sp->ref, sa * cosf(beta)));
    return v3_add(r, v3_scale(sp->ortho, sa * sinf(beta)));
}

bool mesh_has_custom_normals(const Mesh* m) {
    const MeshAttr* a = mesh_attr_find(m, MESH_ATTR_CUSTOM_NORMAL);
    return a && a->domain == MESH_ATTR_CORNER && a->comps == 2 && a->btype == MATTR_B_INT16_2D && !m->wn.on;
}

void mesh_custom_normals_apply(Mesh* m, const vec3* fn_in) {
    if (!mesh_has_custom_normals(m) || !m->loop_count || m->rvert_count != m->loop_count) return;
    const float* cl = mesh_attr_find(m, MESH_ATTR_CUSTOM_NORMAL)->data;
    uint32_t F = m->face_count, L = m->loop_count, V = m->vert_count;
    uint32_t* lface = malloc(sizeof *lface * L);
    uint32_t* ledge = mesh_loop_edges(m);
    uint32_t ne = m->edge_count + m->loose_count;
    uint32_t (*ec)[2] = malloc(sizeof *ec * (ne ? ne : 1));
    uint8_t* uses = calloc(ne ? ne : 1, 1);
    uint8_t* sharp = calloc(ne ? ne : 1, 1);
    uint8_t* done = calloc(L, 1);
    vec3* fn_own = fn_in ? NULL : malloc(sizeof *fn_own * (F ? F : 1));
    vec3* edges = malloc(sizeof *edges * (L + 2));
    uint32_t* fan = malloc(sizeof *fan * (L + 1));
    if (!lface || !ledge || !ec || !uses || !sharp || !done || (!fn_in && !fn_own) || !edges || !fan) goto out;
    const vec3* fn = fn_in ? fn_in : fn_own;
    for (uint32_t f = 0; f < F; f++) {
        if (fn_own) fn_own[f] = mesh_face_normal(m, f);
        for (uint32_t k = 0; k < m->face_size[f]; k++) lface[m->face_start[f] + k] = f;
    }
    for (uint32_t l = 0; l < L; l++) {
        uint32_t e = ledge[l];
        if (e >= ne) continue;
        if (uses[e] < 2) ec[e][uses[e]] = l;
        if (uses[e] < 255) uses[e]++;
    }
#define NEXT(l) (m->face_start[lface[l]] + ((l) - m->face_start[lface[l]] + 1) % m->face_size[lface[l]])
#define PREV(l) (m->face_start[lface[l]] + ((l) - m->face_start[lface[l]] + m->face_size[lface[l]] - 1) % m->face_size[lface[l]])
    // Blender's sharp edges for the normals: marked, of a flat face, not two faces, faces of opposite windings, past
    // the auto smooth angle
    float cos_auto = m->auto_smooth ? cosf(m->auto_smooth_angle) : -2.0f;
    for (uint32_t e = 0; e < ne; e++) {
        if (uses[e] != 2) {
            sharp[e] = 1;
            continue;
        }
        uint32_t a = ec[e][0], b = ec[e][1];
        bool s = (e < m->edge_count && m->eflag && (m->eflag[e] & MESH_EDGE_SHARP)) || !mesh_face_smooth(m, lface[a]) ||
                 !mesh_face_smooth(m, lface[b]) || m->loops[a] == m->loops[b] ||
                 v3_dot(fn[lface[a]], fn[lface[b]]) < cos_auto;
        sharp[e] = s;
    }
    for (uint32_t c = 0; c < L; c++) {
        if (done[c]) continue;
        uint32_t P = m->loops[c];
        vec3 pp = m->co[P];
        uint32_t e_own = ledge[c], cprev = PREV(c), e_prev = ledge[cprev];
        bool s_own = e_own >= ne || sharp[e_own], s_prev = e_prev >= ne || sharp[e_prev];
        LnorSpace sp;
        int nfan = 0;
        if (s_own && s_prev) { // a single corner: its face's normal
            vec3 vc = cn_norm(v3_sub(m->co[m->loops[NEXT(c)]], pp)), vp = cn_norm(v3_sub(m->co[m->loops[cprev]], pp));
            lnor_space_define(&sp, fn[lface[c]], vc, vp, NULL, 0);
            fan[nfan++] = c;
        } else {
            // A fan starts at a corner whose own edge is sharp, or (all smooth around the vertex) at its first corner
            vec3 vec_org = cn_norm(v3_sub(m->co[m->loops[NEXT(c)]], pp)), vec_prev = vec_org, vec_curr = vec_org;
            vec3 lnor = v3(0, 0, 0);
            int nedges = 0;
            edges[nedges++] = vec_org;
            uint32_t curr = cprev, vert = c, face = lface[c];
            bool cyclic = false, ok = true;
            for (uint32_t guard = 0;; guard++) {
                if (guard > L) {
                    ok = false;
                    break;
                }
                uint32_t e = ledge[curr];
                uint32_t ov = m->loops[curr] == P ? m->loops[NEXT(curr)] : m->loops[curr];
                vec_curr = cn_norm(v3_sub(m->co[ov], pp));
                lnor = v3_add(lnor, v3_scale(fn[face], cn_saacos(v3_dot(vec_curr, vec_prev))));
                fan[nfan++] = vert;
                if (e != e_own) edges[nedges++] = vec_curr;
                if (e == e_own) {
                    cyclic = true;
                    break;
                }
                if (e >= ne || sharp[e]) break;
                vec_prev = vec_curr;
                uint32_t other = ec[e][0] == curr ? ec[e][1] : ec[e][0]; // across the edge (loop_manifold_fan_around_vert_next)
                face = lface[other];
                if (m->loops[other] == P) {
                    vert = other;
                    curr = PREV(other);
                } else {
                    curr = NEXT(other);
                    vert = curr;
                }
                if (nfan >= (int)L) {
                    ok = false;
                    break;
                }
            }
            if (!ok || (!s_own && !cyclic)) { // not a start: its fan begins at the corner with the sharp edge
                continue;
            }
            float len = sqrtf(v3_dot(lnor, lnor));
            if (len == 0.0f) continue; // Blender takes the vertex normal: the automatic one stays
            lnor_space_define(&sp, v3_scale(lnor, 1.0f / len), vec_org, vec_curr, edges, nedges);
        }
        // The fan's custom data: all its corners hold the same (else their average, as Blender fixes them)
        float a0 = cl[(size_t)fan[0] * 2], a1 = cl[(size_t)fan[0] * 2 + 1];
        bool same = true;
        double s0 = 0, s1 = 0;
        for (int k = 0; k < nfan; k++) {
            float x0 = cl[(size_t)fan[k] * 2], x1 = cl[(size_t)fan[k] * 2 + 1];
            same = same && x0 == a0 && x1 == a1;
            s0 += x0, s1 += x1;
        }
        if (!same) a0 = (float)(int)(s0 / nfan), a1 = (float)(int)(s1 / nfan);
        vec3 n = sp.alpha == 0.0f && sp.beta == 0.0f ? v3(m->rverts[fan[0]].nrm[0], m->rverts[fan[0]].nrm[1], m->rverts[fan[0]].nrm[2])
                                                     : lnor_custom(&sp, a0, a1);
        if (getenv("TLENDER_CN_DEBUG"))
            fprintf(stderr, "cn c=%u P=%u fan=%d single=%d alpha=%g beta=%g data=(%g,%g) n=(%.3f %.3f %.3f) lnor=(%.3f %.3f %.3f)\n", c, P,
                    nfan, s_own && s_prev, sp.alpha, sp.beta, a0, a1, n.x, n.y, n.z, sp.lnor.x, sp.lnor.y, sp.lnor.z);
        for (int k = 0; k < nfan; k++) {
            done[fan[k]] = 1;
            MeshVertex* rv = &m->rverts[fan[k]];
            rv->nrm[0] = n.x, rv->nrm[1] = n.y, rv->nrm[2] = n.z;
        }
    }
#undef NEXT
#undef PREV
    (void)V;
out:
    free(lface);
    free(ledge);
    free(ec);
    free(uses);
    free(sharp);
    free(done);
    free(fn_own);
    free(edges);
    free(fan);
}

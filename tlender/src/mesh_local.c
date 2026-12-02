// Region-local mesh operators (mesh_local.h).
#include "mesh_local.h"

#include <stdlib.h>
#include <string.h>

#define NONE UINT32_MAX

// Open-addressing hash of 64-bit keys -> values.
typedef struct Hash {
    uint64_t* keys;
    uint32_t* vals;
    uint32_t cap;
} Hash;

static bool hash_init(Hash* h, uint32_t n) {
    h->cap = 16;
    while (h->cap < n * 2 + 2) h->cap *= 2;
    h->keys = malloc(sizeof *h->keys * h->cap);
    h->vals = malloc(sizeof *h->vals * h->cap);
    if (!h->keys || !h->vals) {
        free(h->keys);
        free(h->vals);
        memset(h, 0, sizeof *h);
        return false;
    }
    memset(h->keys, 0xff, sizeof *h->keys * h->cap);
    return true;
}
static void hash_free(Hash* h) {
    free(h->keys);
    free(h->vals);
    memset(h, 0, sizeof *h);
}
static uint32_t hash_slot(const Hash* h, uint64_t k) {
    uint32_t i = (uint32_t)((k * 0x9E3779B97F4A7C15ull) >> 32) & (h->cap - 1);
    while (h->keys[i] != UINT64_MAX && h->keys[i] != k) i = (i + 1) & (h->cap - 1);
    return i;
}
static void hash_set(Hash* h, uint64_t k, uint32_t v) {
    uint32_t i = hash_slot(h, k);
    if (h->keys[i] == UINT64_MAX) {
        h->keys[i] = k;
        h->vals[i] = v;
    }
}
static uint32_t hash_get(const Hash* h, uint64_t k) {
    if (!h->cap) return NONE;
    uint32_t i = hash_slot(h, k);
    return h->keys[i] == k ? h->vals[i] : NONE;
}
static uint64_t pair_key(uint32_t a, uint32_t b) { return a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a; }
static uint64_t pos_key(vec3 p) {
    uint32_t x, y, z;
    memcpy(&x, &p.x, 4);
    memcpy(&y, &p.y, 4);
    memcpy(&z, &p.z, 4);
    return ((uint64_t)x * 0x9E3779B1u) ^ ((uint64_t)y << 21) ^ ((uint64_t)z << 42) ^ ((uint64_t)z >> 22);
}

static bool edge_has_data(const Mesh* m, uint32_t e) {
    return (m->eflag && m->eflag[e]) || (m->ecrease && m->ecrease[e] != 0.0f) || (m->ebweight && m->ebweight[e] != 0.0f);
}

uint32_t mesh_local_selection_region(const Mesh* m, uint8_t* fm) {
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        uint8_t on = 0;
        for (uint32_t i = 0; i < k && !on; i++) on = m->vsel[m->loops[s + i]];
        fm[f] = on;
        n += on;
    }
    return n;
}

void mesh_local_free(MeshLocal* L) {
    if (L->active) mesh_free(&L->sub);
    free(L->bound);
    free(L->kept_pairs);
    free(L->kept_flag);
    free(L->kept_crease);
    free(L->kept_bw);
    memset(L, 0, sizeof *L);
}

bool mesh_local_begin(Mesh* m, const uint8_t* fm, MeshLocal* L) {
    memset(L, 0, sizeof *L);
    uint32_t V = m->vert_count, F = m->face_count;
    uint8_t* cls = calloc(V + 1, 1); // bit 1: used by a region face, bit 2: by a kept face or loose edge
    uint32_t* remap = malloc(sizeof *remap * (V + 1));
    uint32_t* submap = malloc(sizeof *submap * (V + 1));
    if (!cls || !remap || !submap) {
        free(cls);
        free(remap);
        free(submap);
        return false;
    }
    uint32_t nreg = 0;
    for (uint32_t f = 0; f < F; f++) {
        uint8_t bit = fm[f] ? 1 : 2;
        nreg += fm[f] ? 1 : 0;
        for (uint32_t l = m->face_start[f]; l < m->face_start[f] + m->face_size[f]; l++) cls[m->loops[l]] |= bit;
    }
    // loose edges with a selected end go with the region (Fill, Bridge... use them); the others stay. Selected
    // vertices nothing uses go too.
    uint32_t nloose_reg = 0;
    uint8_t* lreg = calloc(m->loose_count + 1, 1); // per loose edge: goes with the region
    for (uint32_t e = 0; e < m->loose_count; e++) {
        uint32_t a = m->loose[e][0], b = m->loose[e][1];
        uint8_t bit = lreg && (m->vsel[a] || m->vsel[b]) ? 1 : 2; // (no memory: they all stay)
        if (lreg) lreg[e] = bit == 1;
        cls[a] |= bit, cls[b] |= bit;
        nloose_reg += bit == 1;
    }
    for (uint32_t v = 0; v < V; v++)
        if (!cls[v] && m->vsel[v]) cls[v] = 1, nloose_reg++;
    if (!nreg && !nloose_reg) {
        free(lreg);
        free(cls);
        free(remap);
        free(submap);
        return false;
    }
    // flagged edges of the whole mesh (usually few), to split between the kept part and the region
    Hash flagged = { 0 };
    uint32_t nflag = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) nflag += edge_has_data(m, e);
    if (nflag && hash_init(&flagged, nflag))
        for (uint32_t e = 0; e < m->edge_count; e++)
            if (edge_has_data(m, e)) hash_set(&flagged, pair_key(m->edges[e][0], m->edges[e][1]), e);
    // the region as its own mesh, vertices in the original order
    Mesh* s = &L->sub;
    mesh_reset(s);
    s->auto_smooth = m->auto_smooth;
    s->auto_smooth_angle = m->auto_smooth_angle;
    s->wn = m->wn;
    s->no_uv = m->no_uv;
    memcpy(s->uv_name, m->uv_name, sizeof s->uv_name);
    for (int g = 0; g < m->vgroup_count; g++) mesh_vgroup_add(s, m->vgroups[g].name);
    s->vgroup_active = m->vgroup_active;
    if (m->pick_name_count) {
        s->pick_names = malloc(sizeof *s->pick_names * (size_t)m->pick_name_count);
        if (s->pick_names) {
            memcpy(s->pick_names, m->pick_names, sizeof *s->pick_names * (size_t)m->pick_name_count);
            s->pick_name_count = m->pick_name_count;
        }
    }
    uint32_t keep = 0;
    for (uint32_t v = 0; v < V; v++) {
        submap[v] = NONE;
        remap[v] = (cls[v] & 2) || !cls[v] ? keep++ : NONE; // vertices nothing uses stay too
        if (cls[v] & 1) {
            uint32_t si = mesh_add_vert(s, m->co[v]);
            s->vsel[si] = m->vsel[v];
            for (int g = 0; g < m->vgroup_count && g < s->vgroup_count; g++) s->vgroups[g].w[si] = m->vgroups[g].w[v];
            submap[v] = si;
        }
    }
    L->bound = malloc(sizeof *L->bound * (s->vert_count + 1));
    if (!L->bound) {
        mesh_free(s);
        hash_free(&flagged);
        free(lreg);
        free(cls);
        free(remap);
        free(submap);
        return false;
    }
    for (uint32_t v = 0; v < V; v++)
        if (submap[v] != NONE) L->bound[submap[v]] = (cls[v] & 2) ? remap[v] : NONE;
    uint32_t vbuf[64];
    // region edge data (pairs used by a region face) and kept edge data (pairs used by a kept face)
    uint32_t (*spairs)[2] = NULL;
    uint32_t sp_n = 0, sp_cap = 0;
    uint32_t* sp_src = NULL;
    Hash kept_seen = { 0 }, reg_seen = { 0 };
    if (nflag) {
        hash_init(&kept_seen, nflag);
        hash_init(&reg_seen, nflag);
    }
    for (uint32_t f = 0; f < F; f++) {
        uint32_t st = m->face_start[f], n = m->face_size[f];
        if (fm[f]) {
            uint32_t* vv = n <= 64 ? vbuf : malloc(sizeof *vv * n);
            if (!vv) continue;
            for (uint32_t i = 0; i < n; i++) vv[i] = submap[m->loops[st + i]];
            mesh_add_face_uv(s, vv, m->uv ? (const float(*)[2])(m->uv + st) : NULL, n);
            uint32_t sf = s->face_count - 1;
            s->face_mat[sf] = m->face_mat ? m->face_mat[f] : 0;
            s->fflag[sf] = m->fflag ? m->fflag[f] : 0;
            s->face_pick[sf] = m->face_pick ? m->face_pick[f] : 0;
            if (m->lflag) memcpy(s->lflag + s->loop_count - n, m->lflag + st, n);
            if (vv != vbuf) free(vv);
        }
        if (!nflag) continue;
        for (uint32_t i = 0; i < n; i++) {
            uint32_t a = m->loops[st + i], b = m->loops[st + (i + 1) % n];
            uint64_t k = pair_key(a, b);
            uint32_t e = hash_get(&flagged, k);
            if (e == NONE) continue;
            Hash* seen = fm[f] ? &reg_seen : &kept_seen;
            if (hash_get(seen, k) != NONE) continue;
            hash_set(seen, k, e);
            if (fm[f]) {
                if (sp_n == sp_cap) {
                    sp_cap = sp_cap ? sp_cap * 2 : 32;
                    spairs = realloc(spairs, sizeof *spairs * sp_cap);
                    sp_src = realloc(sp_src, sizeof *sp_src * sp_cap);
                    if (!spairs || !sp_src) break;
                }
                spairs[sp_n][0] = submap[a];
                spairs[sp_n][1] = submap[b];
                sp_src[sp_n++] = e;
            } else {
                L->kept_pairs = realloc(L->kept_pairs, sizeof *L->kept_pairs * (L->kept_count + 1));
                L->kept_flag = realloc(L->kept_flag, L->kept_count + 1);
                L->kept_crease = realloc(L->kept_crease, sizeof *L->kept_crease * (L->kept_count + 1));
                L->kept_bw = realloc(L->kept_bw, sizeof *L->kept_bw * (L->kept_count + 1));
                if (!L->kept_pairs || !L->kept_flag || !L->kept_crease || !L->kept_bw) continue;
                L->kept_pairs[L->kept_count][0] = remap[a];
                L->kept_pairs[L->kept_count][1] = remap[b];
                L->kept_flag[L->kept_count] = m->eflag ? m->eflag[e] : 0;
                L->kept_crease[L->kept_count] = mesh_edge_crease(m, e);
                L->kept_bw[L->kept_count] = mesh_edge_bweight(m, e);
                L->kept_count++;
            }
        }
    }
    hash_free(&kept_seen);
    hash_free(&reg_seen);
    for (uint32_t e = 0; e < m->loose_count; e++) // the region's loose edges
        if (lreg && lreg[e])
            mesh_add_loose_edge(s, submap[m->loose[e][0]], submap[m->loose[e][1]]);
    mesh_rebuild(s);
    if (sp_n) { // the region's edge data
        Hash se;
        if (hash_init(&se, s->edge_count)) {
            for (uint32_t e = 0; e < s->edge_count; e++) hash_set(&se, pair_key(s->edges[e][0], s->edges[e][1]), e);
            bool cr = false, bw = false;
            for (uint32_t i = 0; i < sp_n; i++) {
                cr = cr || mesh_edge_crease(m, sp_src[i]) != 0.0f;
                bw = bw || mesh_edge_bweight(m, sp_src[i]) != 0.0f;
            }
            float* sc = cr ? mesh_edge_values(s, true) : NULL;
            float* sb = bw ? mesh_edge_values(s, false) : NULL;
            for (uint32_t i = 0; i < sp_n; i++) {
                uint32_t e = hash_get(&se, pair_key(spairs[i][0], spairs[i][1]));
                if (e == NONE) continue;
                s->eflag[e] = m->eflag ? m->eflag[sp_src[i]] : 0;
                if (sc) sc[e] = mesh_edge_crease(m, sp_src[i]);
                if (sb) sb[e] = mesh_edge_bweight(m, sp_src[i]);
            }
            hash_free(&se);
            mesh_shading_changed(s);
        }
    }
    free(spairs);
    free(sp_src);
    hash_free(&flagged);
    // m keeps the rest: vertices renumbered in order, kept faces in order
    for (uint32_t v = 0; v < V; v++) {
        uint32_t nv = remap[v];
        if (nv == NONE || nv == v) continue;
        m->co[nv] = m->co[v];
        m->vsel[nv] = m->vsel[v];
        for (int g = 0; g < m->vgroup_count; g++) m->vgroups[g].w[nv] = m->vgroups[g].w[v];
    }
    uint32_t nf = 0, nl = 0;
    for (uint32_t f = 0; f < F; f++) {
        if (fm[f]) continue;
        uint32_t st = m->face_start[f], n = m->face_size[f];
        for (uint32_t i = 0; i < n; i++) m->loops[nl + i] = remap[m->loops[st + i]];
        if (nl != st) {
            if (m->uv) memmove(m->uv + nl, m->uv + st, sizeof *m->uv * n);
            if (m->lflag) memmove(m->lflag + nl, m->lflag + st, n);
        }
        m->face_start[nf] = nl;
        m->face_size[nf] = n;
        if (m->face_mat) m->face_mat[nf] = m->face_mat[f];
        if (m->fflag) m->fflag[nf] = m->fflag[f];
        if (m->face_pick) m->face_pick[nf] = m->face_pick[f];
        nl += n;
        nf++;
    }
    uint32_t kl = 0; // the kept loose edges (the region's went to it), renumbered
    for (uint32_t e = 0; e < m->loose_count; e++) {
        uint32_t a = m->loose[e][0], b = m->loose[e][1];
        if (lreg && lreg[e]) continue;
        m->loose[kl][0] = remap[a];
        m->loose[kl++][1] = remap[b];
    }
    m->loose_count = kl;
    m->vert_count = keep;
    m->face_count = nf;
    m->loop_count = nl;
    m->edge_count = 0; // rebuilt at apply
    L->keep_verts = keep;
    L->keep_faces = nf;
    L->keep_loops = nl;
    L->keep_loose = m->loose_count;
    L->active = true;
    free(lreg);
    free(cls);
    free(remap);
    free(submap);
    return true;
}

uint32_t mesh_local_apply(Mesh* m, MeshLocal* L, MeshOpFn op, const void* params) {
    if (!L->active) return 0;
    // the previous result goes
    m->vert_count = L->keep_verts;
    m->face_count = L->keep_faces;
    m->loop_count = L->keep_loops;
    m->loose_count = L->keep_loose;
    Mesh tmp;
    mesh_copy(&tmp, &L->sub);
    uint32_t r = op ? op(&tmp, params) : 0;
    L->result = r;
    // vertices: the region's boundary vertices (by exact position, the operators copy them bit for bit) map back
    Hash bpos = { 0 };
    uint32_t nb = 0;
    for (uint32_t v = 0; v < L->sub.vert_count; v++) nb += L->bound[v] != NONE;
    if (nb && hash_init(&bpos, nb))
        for (uint32_t v = 0; v < L->sub.vert_count; v++)
            if (L->bound[v] != NONE) hash_set(&bpos, pos_key(L->sub.co[v]), v);
    uint32_t* fi = malloc(sizeof *fi * (tmp.vert_count + 1));
    uint8_t* used_bound = calloc(L->sub.vert_count + 1, 1);
    if (!fi || !used_bound) {
        free(fi);
        free(used_bound);
        hash_free(&bpos);
        mesh_free(&tmp);
        return 0;
    }
    for (uint32_t v = 0; v < tmp.vert_count; v++) {
        uint32_t sv = hash_get(&bpos, pos_key(tmp.co[v]));
        if (sv != NONE && !used_bound[sv] && L->sub.co[sv].x == tmp.co[v].x && L->sub.co[sv].y == tmp.co[v].y &&
            L->sub.co[sv].z == tmp.co[v].z) {
            used_bound[sv] = 1;
            fi[v] = L->bound[sv];
            m->vsel[fi[v]] = tmp.vsel[v];
            continue;
        }
        fi[v] = mesh_add_vert(m, tmp.co[v]);
        m->vsel[fi[v]] = tmp.vsel[v];
        for (int g = 0; g < m->vgroup_count && g < tmp.vgroup_count; g++) m->vgroups[g].w[fi[v]] = tmp.vgroups[g].w[v];
    }
    hash_free(&bpos);
    free(used_bound);
    uint32_t vbuf[64];
    for (uint32_t f = 0; f < tmp.face_count; f++) {
        uint32_t st = tmp.face_start[f], n = tmp.face_size[f];
        uint32_t* vv = n <= 64 ? vbuf : malloc(sizeof *vv * n);
        if (!vv) continue;
        for (uint32_t i = 0; i < n; i++) vv[i] = fi[tmp.loops[st + i]];
        mesh_add_face_uv(m, vv, tmp.uv ? (const float(*)[2])(tmp.uv + st) : NULL, n);
        uint32_t mf = m->face_count - 1;
        m->face_mat[mf] = tmp.face_mat ? tmp.face_mat[f] : 0;
        m->fflag[mf] = tmp.fflag ? tmp.fflag[f] : 0;
        m->face_pick[mf] = tmp.face_pick ? tmp.face_pick[f] : 0;
        if (tmp.lflag) memcpy(m->lflag + m->loop_count - n, tmp.lflag + st, n);
        if (vv != vbuf) free(vv);
    }
    for (uint32_t e = 0; e < tmp.loose_count; e++) mesh_add_loose_edge(m, fi[tmp.loose[e][0]], fi[tmp.loose[e][1]]);
    // the edges the rebuild carries data from: the kept part's and the region result's flagged ones only
    uint32_t nflag = L->kept_count;
    for (uint32_t e = 0; e < tmp.edge_count; e++) nflag += edge_has_data(&tmp, e);
    bool any_cr = false, any_bw = false;
    for (uint32_t i = 0; i < L->kept_count; i++) {
        any_cr = any_cr || L->kept_crease[i] != 0.0f;
        any_bw = any_bw || L->kept_bw[i] != 0.0f;
    }
    any_cr = any_cr || tmp.ecrease;
    any_bw = any_bw || tmp.ebweight;
    if (nflag > m->edge_cap) {
        uint32_t (*ne)[2] = realloc(m->edges, sizeof *ne * nflag);
        if (ne) {
            m->edges = ne;
            m->edge_cap = nflag;
        } else {
            nflag = 0;
        }
    }
    uint8_t* ef = realloc(m->eflag, nflag + 1);
    if (ef) m->eflag = ef;
    free(m->ecrease);
    free(m->ebweight);
    m->ecrease = any_cr ? calloc(nflag + 1, sizeof *m->ecrease) : NULL;
    m->ebweight = any_bw ? calloc(nflag + 1, sizeof *m->ebweight) : NULL;
    uint32_t k = 0;
    if (ef && nflag) {
        for (uint32_t i = 0; i < L->kept_count; i++, k++) {
            m->edges[k][0] = L->kept_pairs[i][0];
            m->edges[k][1] = L->kept_pairs[i][1];
            m->eflag[k] = L->kept_flag[i];
            if (m->ecrease) m->ecrease[k] = L->kept_crease[i];
            if (m->ebweight) m->ebweight[k] = L->kept_bw[i];
        }
        for (uint32_t e = 0; e < tmp.edge_count; e++) {
            if (!edge_has_data(&tmp, e)) continue;
            m->edges[k][0] = fi[tmp.edges[e][0]];
            m->edges[k][1] = fi[tmp.edges[e][1]];
            m->eflag[k] = tmp.eflag ? tmp.eflag[e] : 0;
            if (m->ecrease) m->ecrease[k] = mesh_edge_crease(&tmp, e);
            if (m->ebweight) m->ebweight[k] = mesh_edge_bweight(&tmp, e);
            k++;
        }
    }
    m->edge_count = k;
    // mesh-level settings an operator may change (Harden Normals turns the Weighted Normal on)
    m->wn = tmp.wn;
    m->auto_smooth = tmp.auto_smooth;
    m->auto_smooth_angle = tmp.auto_smooth_angle;
    m->no_uv = tmp.no_uv;
    free(fi);
    mesh_free(&tmp);
    mesh_rebuild(m);
    m->uv_revision++;
    m->shade_revision++;
    if (m->vgroup_count) m->weight_revision++;
    m->pick_revision++;
    m->infl_valid = false;
    L->applied = true;
    return r;
}

uint32_t mesh_op_local(Mesh* m, const uint8_t* extra_faces, MeshOpFn op, const void* params) {
    uint8_t* fm = malloc(m->face_count + 1);
    if (!fm) return 0;
    mesh_local_selection_region(m, fm);
    if (extra_faces)
        for (uint32_t f = 0; f < m->face_count; f++) fm[f] = fm[f] || extra_faces[f];
    MeshLocal L;
    uint32_t r = 0;
    if (mesh_local_begin(m, fm, &L)) {
        r = mesh_local_apply(m, &L, op, params);
        mesh_local_free(&L);
    }
    free(fm);
    return r;
}

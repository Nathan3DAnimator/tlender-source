// Merge tests (tlender_tests merge; included by test_core.c): Merge (M), Merge by Distance and Join against Blender 5.1
// (tests/merge_ref.inc, from tools/merge_ref.py: vertices, faces, the UV of every corner, weights, materials, smooth
// faces, seam/sharp edges, loose edges, selection), the distance search (Blender's order, chains, threads, reuse),
// Auto Merge with Split Edges & Faces, the seams of Merge Meshes and the options Blender doesn't have. Modes: merge
// (all), merge-ref, bench-merge [verts] (millions of vertices; the Blender side is tools/merge_bench.py).
#include "mesh_merge.h"

typedef struct MergeRefMesh {
    int nv, nf, nl, has_uv, ng, nef, nlo, nslots;
    const float* co;
    const int* fs;
    const int* lp;
    const float* uv;
    const float* w;         // nv x ng
    const int* mat;
    const unsigned char* sm;
    const int* ef;          // a, b, flags (1 seam, 2 sharp)
    const int* lo;          // loose edges
    const unsigned char* sel;
    const char* const* gn;  // group names
    const char* const* sl;  // slot material names ("" empty)
} MergeRefMesh;

typedef struct MergeRefCase {
    const char* name;
    int op;                 // MergeType, 5: Merge by Distance
    int uvs, first, last;
    float threshold;
    int unselected;
    float cursor[3];
    MergeRefMesh in, out;
} MergeRefCase;

typedef struct MergeRefJoinInput {
    MergeRefMesh mesh;
    float loc[3], rot[3], scale[3];
} MergeRefJoinInput;

#include "merge_ref.inc"

// The reference mesh in a Tlender mesh (rebuilt).
static void mg_mesh(Mesh* m, const MergeRefMesh* r) {
    mesh_reset(m);
    for (int v = 0; v < r->nv; v++) mesh_add_vert(m, v3(r->co[v * 3], r->co[v * 3 + 1], r->co[v * 3 + 2]));
    for (int g = 0; g < r->ng; g++) {
        int dg = mesh_vgroup_add(m, r->gn[g]);
        for (int v = 0; v < r->nv; v++) m->vgroups[dg].w[v] = r->w[v * r->ng + g];
    }
    uint32_t buf[64];
    float uv[64][2];
    for (int f = 0, l = 0; f < r->nf; l += r->fs[f], f++) {
        for (int k = 0; k < r->fs[f]; k++) {
            buf[k] = (uint32_t)r->lp[l + k];
            uv[k][0] = r->has_uv ? r->uv[(l + k) * 2] : 0.0f;
            uv[k][1] = r->has_uv ? r->uv[(l + k) * 2 + 1] : 0.0f;
        }
        mesh_add_face_uv(m, buf, (const float(*)[2])uv, (uint32_t)r->fs[f]);
        m->face_mat[f] = (uint16_t)r->mat[f];
        m->fflag[f] = r->sm[f] ? MESH_FACE_SMOOTH : 0;
    }
    m->no_uv = !r->has_uv;
    for (int e = 0; e < r->nlo; e++) mesh_add_loose_edge(m, (uint32_t)r->lo[e * 2], (uint32_t)r->lo[e * 2 + 1]);
    mesh_rebuild(m);
    for (int e = 0; e < r->nef; e++) {
        uint32_t p[1][2] = { { (uint32_t)r->ef[e * 3], (uint32_t)r->ef[e * 3 + 1] } };
        if (r->ef[e * 3 + 2] & 1) mesh_set_seam_pairs(m, (const uint32_t(*)[2])p, 1, true);
        if (r->ef[e * 3 + 2] & 2) mesh_set_sharp_pairs(m, (const uint32_t(*)[2])p, 1, true);
    }
    for (int v = 0; v < r->nv; v++) m->vsel[v] = r->sel[v] != 0;
    mesh_shading_changed(m);
}

// Each Tlender vertex to the reference vertex at its place (-1: none or two of them there).
static int* mg_vertex_map(const Mesh* m, const MergeRefMesh* r, float tol) {
    int* map = malloc(sizeof *map * (m->vert_count ? m->vert_count : 1));
    for (uint32_t v = 0; v < m->vert_count; v++) {
        map[v] = -1;
        for (int k = 0; k < r->nv; k++) {
            vec3 d = v3_sub(m->co[v], v3(r->co[k * 3], r->co[k * 3 + 1], r->co[k * 3 + 2]));
            if (fabsf(d.x) <= tol && fabsf(d.y) <= tol && fabsf(d.z) <= tol) map[v] = map[v] == -1 ? k : -2;
        }
    }
    return map;
}

// A face's vertices rotated to start at the smallest (the winding kept), as text.
static void mg_face_key(const int* v, int n, char* out, size_t cap) {
    int k = 0;
    for (int i = 1; i < n; i++)
        if (v[i] < v[k]) k = i;
    size_t w = 0;
    for (int i = 0; i < n && w + 12 < cap; i++) w += (size_t)snprintf(out + w, cap - w, "%d,", v[(k + i) % n]);
}

typedef struct MgCompare {
    bool verts, order, faces, uvs, mats, smooth, flags, loose, weights, sel;
    char why[160];
} MgCompare;

// The Tlender mesh against the reference: vertices (by place, and in order when order), faces (cycles in the
// reference's numbering, winding kept), per corner UVs, per face material and smooth flag, edge flags, loose edges,
// weights (by group name) and selection.
static MgCompare mg_compare(const Mesh* m, const MergeRefMesh* r, bool order, float uv_tol) {
    MgCompare c;
    memset(&c, 0, sizeof c);
    int* map = mg_vertex_map(m, r, 2e-5f);
    c.verts = (int)m->vert_count == r->nv;
    for (uint32_t v = 0; v < m->vert_count && c.verts; v++) c.verts = map[v] >= 0;
    if (!c.verts) snprintf(c.why, sizeof c.why, "vértices %u x %d", m->vert_count, r->nv);
    c.order = c.verts;
    for (uint32_t v = 0; v < m->vert_count && c.order && order; v++) c.order = map[v] == (int)v;
    if (!c.verts) {
        free(map);
        return c;
    }
    // faces of the reference by key
    char (*rk)[256] = malloc(sizeof *rk * (size_t)(r->nf ? r->nf : 1));
    int* rstart = malloc(sizeof *rstart * (size_t)(r->nf ? r->nf : 1));
    bool* used = calloc((size_t)(r->nf ? r->nf : 1), 1);
    for (int f = 0, l = 0; f < r->nf; l += r->fs[f], f++) {
        rstart[f] = l;
        mg_face_key(r->lp + l, r->fs[f], rk[f], sizeof rk[f]);
    }
    c.faces = (int)m->face_count == r->nf;
    c.uvs = c.mats = c.smooth = true;
    if (!c.faces) snprintf(c.why, sizeof c.why, "faces %u x %d", m->face_count, r->nf);
    for (uint32_t f = 0; f < m->face_count && c.faces; f++) {
        int vv[64], n = (int)m->face_size[f];
        for (int i = 0; i < n; i++) vv[i] = map[m->loops[m->face_start[f] + i]];
        char key[256];
        mg_face_key(vv, n, key, sizeof key);
        int hit = -1;
        for (int q = 0; q < r->nf && hit < 0; q++)
            if (!used[q] && r->fs[q] == n && strcmp(rk[q], key) == 0) hit = q;
        if (hit < 0) {
            c.faces = false;
            snprintf(c.why, sizeof c.why, "face %u (%s) não está na referência", f, key);
            break;
        }
        used[hit] = true;
        c.mats = c.mats && m->face_mat[f] == r->mat[hit];
        c.smooth = c.smooth && mesh_face_smooth(m, f) == (r->sm[hit] != 0);
        for (int i = 0; i < n && r->has_uv; i++) { // the corner at the same vertex
            for (int k = 0; k < n; k++) {
                if (r->lp[rstart[hit] + k] != vv[i]) continue;
                float du = fabsf(m->uv[m->face_start[f] + i][0] - r->uv[(rstart[hit] + k) * 2]);
                float dv = fabsf(m->uv[m->face_start[f] + i][1] - r->uv[(rstart[hit] + k) * 2 + 1]);
                if (du > uv_tol || dv > uv_tol) {
                    if (c.uvs) snprintf(c.why, sizeof c.why, "UV da face %u canto %d: (%g %g) x (%g %g)", f, i,
                                        m->uv[m->face_start[f] + i][0], m->uv[m->face_start[f] + i][1],
                                        r->uv[(rstart[hit] + k) * 2], r->uv[(rstart[hit] + k) * 2 + 1]);
                    c.uvs = false;
                }
            }
        }
    }
    // edge flags and loose edges as sets of reference pairs
    int nflag = 0;
    c.flags = true;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        int fl = (mesh_edge_seam(m, e) ? 1 : 0) | (mesh_edge_sharp(m, e) ? 2 : 0);
        if (!fl) continue;
        nflag++;
        int a = map[m->edges[e][0]], b = map[m->edges[e][1]];
        bool found = false;
        for (int q = 0; q < r->nef && !found; q++) {
            int ra = r->ef[q * 3], rb = r->ef[q * 3 + 1];
            found = ((ra == a && rb == b) || (ra == b && rb == a)) && r->ef[q * 3 + 2] == fl;
        }
        if (!found && c.flags) snprintf(c.why, sizeof c.why, "aresta %d-%d com flags %d não está na referência", a, b, fl);
        c.flags = c.flags && found;
    }
    if (nflag != r->nef && c.flags) snprintf(c.why, sizeof c.why, "arestas marcadas %d x %d", nflag, r->nef);
    c.flags = c.flags && nflag == r->nef;
    c.loose = (int)m->loose_count == r->nlo;
    for (uint32_t e = 0; e < m->loose_count && c.loose; e++) {
        int a = map[m->loose[e][0]], b = map[m->loose[e][1]];
        bool found = false;
        for (int q = 0; q < r->nlo && !found; q++)
            found = (r->lo[q * 2] == a && r->lo[q * 2 + 1] == b) || (r->lo[q * 2] == b && r->lo[q * 2 + 1] == a);
        c.loose = found;
    }
    c.weights = m->vgroup_count == r->ng;
    for (int g = 0; g < r->ng && c.weights; g++) {
        int tg = mesh_vgroup_find(m, r->gn[g]);
        c.weights = tg >= 0;
        for (uint32_t v = 0; v < m->vert_count && c.weights; v++)
            c.weights = fabsf(m->vgroups[tg].w[v] - r->w[map[v] * r->ng + g]) < 1e-5f;
    }
    c.sel = true;
    for (uint32_t v = 0; v < m->vert_count && c.sel; v++) c.sel = m->vsel[v] == (r->sel[map[v]] != 0);
    free(rk);
    free(rstart);
    free(used);
    free(map);
    return c;
}

static void test_merge_blender(void) {
    printf("Mesclar (M), por distância: contra o Blender 5.1\n");
    int ncase = (int)(sizeof k_merge_ref / sizeof k_merge_ref[0]);
    for (int i = 0; i < ncase; i++) {
        const MergeRefCase* rc = &k_merge_ref[i];
        static Mesh m;
        mg_mesh(&m, &rc->in);
        MergeStats st;
        bool collapse = rc->op == MERGE_COLLAPSE;
        if (rc->op < MERGE_TYPE_COUNT) {
            MergeOptions o;
            merge_options_default(&o);
            o.type = (uint8_t)rc->op;
            o.cursor = v3(rc->cursor[0], rc->cursor[1], rc->cursor[2]);
            o.first = rc->first >= 0 ? (uint32_t)rc->first : UINT32_MAX;
            o.last = rc->last >= 0 ? (uint32_t)rc->last : UINT32_MAX;
            o.weld.uv = rc->uvs ? MERGE_UV_AVERAGE : MERGE_UV_KEEP;
            int removed = mesh_merge_selected(&m, &o, &st);
            CHECK(removed == rc->in.nv - rc->out.nv, "%s: %d vértices removidos (Blender %d)", rc->name, removed,
                  rc->in.nv - rc->out.nv);
        } else {
            MergeDistOptions o;
            merge_dist_options_default(&o);
            o.dist = rc->threshold;
            o.unselected = rc->unselected != 0;
            o.center = !getenv("TLENDER_MERGE_NOCENTER");
            o.order = getenv("TLENDER_MERGE_INDEX") ? MERGE_ORDER_INDEX : MERGE_ORDER_BLENDER;
            uint32_t removed = mesh_merge_by_distance(&m, &o, &st);
            CHECK((int)removed == rc->in.nv - rc->out.nv, "%s: %u vértices removidos (Blender %d)", rc->name, removed,
                  rc->in.nv - rc->out.nv);
        }
        MgCompare c = mg_compare(&m, &rc->out, !collapse, 1e-4f);
        CHECK(c.verts && c.order, "%s: vértices nos mesmos lugares%s (%s)", rc->name, collapse ? "" : " e na mesma ordem", c.why);
        CHECK(c.faces, "%s: faces iguais (%s)", rc->name, c.why);
        CHECK(c.uvs, "%s: UV de cada canto (%s)", rc->name, c.why);
        CHECK(c.mats && c.smooth, "%s: material e suave de cada face", rc->name);
        CHECK(c.flags, "%s: arestas seam/vivas (%s)", rc->name, c.why);
        CHECK(c.loose, "%s: arestas soltas (%u x %d)", rc->name, m.loose_count, rc->out.nlo);
        if (!collapse) CHECK(c.weights, "%s: pesos dos grupos", rc->name);
        CHECK(c.sel, "%s: seleção", rc->name);
        mesh_free(&m);
    }
}

static void test_join_blender(void) {
    printf("Unir (Ctrl+J): contra o Blender 5.1\n");
    static Scene s;
    scene_init_empty(&s);
    int nin = (int)(sizeof k_join_ref_in / sizeof k_join_ref_in[0]);
    for (int i = 0; i < nin; i++) {
        const MergeRefJoinInput* in = &k_join_ref_in[i];
        int mi = scene_alloc_mesh(&s);
        mg_mesh(&s.meshes[mi], &in->mesh);
        s.meshes[mi].refcount = 1;
        Object* o = scene_new_object(&s, OBJ_MESH, i == 0 ? "Cube" : (i == 1 ? "Plane" : "Cyl"), v3(0, 0, 0));
        o->mesh = mi;
        o->loc = v3(in->loc[0], in->loc[1], in->loc[2]);
        o->rot = v3(in->rot[0], in->rot[1], in->rot[2]);
        o->scale = v3(in->scale[0], in->scale[1], in->scale[2]);
        o->slot_count = in->mesh.nslots;
        for (int k = 0; k < in->mesh.nslots; k++) {
            int found = -1;
            for (int q = 0; q < s.material_count && found < 0; q++)
                if (strcmp(s.materials[q].name, in->mesh.sl[k]) == 0) found = q;
            o->mat_slots[k] = found >= 0 ? found : scene_add_material(&s, in->mesh.sl[k]);
        }
        o->selected = true;
    }
    s.active = 0;
    MergeJoinResult r;
    bool ok = scene_join_objects(&s, NULL, &r);
    CHECK(ok && r.joined == 2 && s.object_count == 1 && s.active == 0, "unir: 2 objetos no ativo (%d objeto(s))", s.object_count);
    for (int i = 0; i < r.freed_count; i++) mesh_free(&s.meshes[r.freed[i]]);
    free(r.freed);
    const Object* a = &s.objects[0];
    Mesh* m = &s.meshes[a->mesh];
    MgCompare c = mg_compare(m, &k_join_ref_out, true, 1e-5f);
    CHECK(c.verts && c.order, "unir: vértices no espaço do ativo, na ordem do Blender (%s)", c.why);
    CHECK(c.faces && c.uvs && c.smooth, "unir: faces, UVs e suave (%s)", c.why);
    CHECK(c.mats, "unir: material de cada face pelos slots novos");
    CHECK(c.flags && c.loose, "unir: arestas marcadas (%s)", c.why);
    CHECK(c.weights, "unir: grupos de vértices por nome (Arm, G1, Extra)");
    bool slots = a->slot_count == k_join_ref_out.nslots;
    for (int k = 0; k < a->slot_count && slots; k++) {
        const char* name = a->mat_slots[k] >= 0 ? s.materials[a->mat_slots[k]].name : "";
        slots = strcmp(name, k_join_ref_out.sl[k]) == 0;
    }
    CHECK(slots, "unir: slots Red, Blue e um vazio (objeto sem materiais)");
    scene_clear(&s);
}

// --- The distance search -----------------------------------------------------------------------------------------------

static uint32_t mg_rand_state = 12345u;
static float mg_rand(void) {
    mg_rand_state = mg_rand_state * 1664525u + 1013904223u;
    return (float)(mg_rand_state >> 8) / 16777216.0f;
}

// The greedy pass by brute force (Blender's calc_duplicates_fast): each point in order not taken takes the free ones in
// range.
static void mg_brute(const vec3* co, uint32_t n, const uint8_t* keep, float dist, const uint32_t* order, uint32_t* t) {
    for (uint32_t i = 0; i < n; i++) t[i] = keep && keep[i] ? i : UINT32_MAX;
    for (uint32_t k = 0; k < n; k++) {
        uint32_t i = order ? order[k] : k;
        if (t[i] != UINT32_MAX && t[i] != i) continue;
        bool any = false;
        for (uint32_t j = 0; j < n; j++) {
            if (j == i || t[j] != UINT32_MAX) continue;
            vec3 d = v3_sub(co[j], co[i]);
            if (v3_dot(d, d) <= dist * dist) {
                t[j] = i;
                any = true;
            }
        }
        if (any) t[i] = i;
    }
    for (uint32_t i = 0; i < n; i++)
        if (t[i] == UINT32_MAX) t[i] = i;
}

static void test_merge_finder(void) {
    printf("Mesclar: busca por distância (força bruta, ordem do Blender, reuso, alvos fixos, grupos, normais)\n");
    enum { N = 3000 };
    static vec3 co[N];
    static uint8_t keep[N];
    static uint32_t ta[N], tb[N], order[N];
    for (int i = 0; i < N; i++) {
        co[i] = v3(mg_rand(), mg_rand(), mg_rand() * 0.2f);
        keep[i] = mg_rand() < 0.3f;
    }
    for (int i = 0; i < 40; i++) co[N - 1 - i] = co[i]; // exact copies too
    MergePoints p = { N, co, NULL, NULL, NULL, NULL, 0.0f };
    static const float dists[] = { 0.0f, 0.004f, 0.02f, 0.05f, 0.011f, 0.0f, 0.08f };
    MergeFinder* reused = merge_finder_new(2.0f);
    bool brute_ok = true, reuse_ok = true, blender_ok = true;
    for (size_t k = 0; k < sizeof dists / sizeof dists[0]; k++) {
        mg_brute(co, N, NULL, dists[k], NULL, ta);
        MergeFinder* f = merge_finder_new(1.0f);
        merge_finder_solve(f, &p, dists[k], MERGE_ORDER_INDEX, tb);
        brute_ok = brute_ok && memcmp(ta, tb, sizeof ta) == 0;
        merge_finder_free(f);
        merge_finder_solve(reused, &p, dists[k], MERGE_ORDER_INDEX, tb); // the modal: one finder, many distances
        reuse_ok = reuse_ok && memcmp(ta, tb, sizeof ta) == 0;
        merge_blender_order(co, NULL, N, order);
        mg_brute(co, N, NULL, dists[k], order, ta);
        merge_finder_solve(reused, &p, dists[k], MERGE_ORDER_BLENDER, tb);
        blender_ok = blender_ok && memcmp(ta, tb, sizeof ta) == 0;
    }
    CHECK(brute_ok, "busca = força bruta em 7 distâncias (0, cópias exatas)");
    CHECK(reuse_ok, "o mesmo finder reaproveitado subindo e descendo a distância");
    CHECK(blender_ok, "ordem da árvore kd do Blender = força bruta nessa ordem");
    p.keep = keep; // Unselected: the kept points are targets only
    mg_brute(co, N, keep, 0.03f, NULL, ta);
    merge_finder_reset(reused);
    merge_finder_solve(reused, &p, 0.03f, MERGE_ORDER_INDEX, tb);
    bool keep_ok = memcmp(ta, tb, sizeof ta) == 0;
    for (int i = 0; i < N && keep_ok; i++) keep_ok = !keep[i] || tb[i] == (uint32_t)i;
    CHECK(keep_ok, "alvos fixos (não selecionados) nunca se juntam a outro");
    // groups and normals: a pair of the same group or with normals apart never merges
    static uint32_t group[N];
    static vec3 nrm[N];
    for (int i = 0; i < N; i++) {
        group[i] = (uint32_t)(i % 3);
        nrm[i] = v3_norm(v3(mg_rand() - 0.5f, mg_rand() - 0.5f, 1.0f));
    }
    MergePoints pg = { N, co, NULL, NULL, group, nrm, cosf(TL_DEG2RAD(30.0f)) };
    merge_finder_reset(reused);
    merge_finder_solve(reused, &pg, 0.05f, MERGE_ORDER_INDEX, tb);
    bool rules = true;
    uint32_t merged = 0;
    for (int i = 0; i < N; i++) {
        uint32_t t = tb[i];
        if (t == (uint32_t)i) continue;
        merged++;
        rules = rules && group[t] != group[i] && v3_dot(nrm[t], nrm[i]) >= cosf(TL_DEG2RAD(30.0f)) - 1e-6f;
    }
    CHECK(rules && merged > 0, "grupos e ângulo da normal respeitados (%u juntados)", merged);
    merge_finder_free(reused);
}

// --- The weld: options Blender doesn't have -----------------------------------------------------------------------

// Two n x n grids (unit squares, with UVs), the second at x + 1 + gap, optionally folded up 90 degrees about its seam.
static void mg_two_grids(Mesh* m, int n, float gap, bool fold, bool flip_second) {
    mesh_reset(m);
    for (int part = 0; part < 2; part++) {
        uint32_t base = m->vert_count;
        for (int j = 0; j <= n; j++)
            for (int i = 0; i <= n; i++) {
                float u = (float)i / n, v = (float)j / n;
                vec3 p = part == 0 ? v3(u, v, 0.0f) : (fold ? v3(1.0f + gap, v, u) : v3(1.0f + gap + u, v, 0.0f));
                mesh_add_vert(m, p);
            }
        for (int j = 0; j < n; j++)
            for (int i = 0; i < n; i++) {
                uint32_t q[4] = { base + (uint32_t)(j * (n + 1) + i), base + (uint32_t)(j * (n + 1) + i + 1),
                                  base + (uint32_t)((j + 1) * (n + 1) + i + 1), base + (uint32_t)((j + 1) * (n + 1) + i) };
                if (part == 1 && flip_second) {
                    uint32_t t = q[1];
                    q[1] = q[3];
                    q[3] = t;
                }
                float uv[4][2];
                for (int k = 0; k < 4; k++) {
                    vec3 c = m->co[q[k]];
                    uv[k][0] = part * 0.5f + (fold && part ? c.z : c.x - part * (1.0f + gap)) * 0.5f;
                    uv[k][1] = c.y;
                }
                mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
                m->fflag[m->face_count - 1] = MESH_FACE_SMOOTH;
            }
    }
    mesh_rebuild(m);
}

static uint32_t mg_count_flag(const Mesh* m, uint8_t flag) {
    uint32_t n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) n += m->eflag[e] & flag ? 1 : 0;
    return n;
}

static void test_merge_weld_options(void) {
    printf("Mesclar: opções (UV corrigida, arestas vivas, seams, média dos pesos, costuras, ângulo)\n");
    static Mesh m;
    // seams between two grids, then Sharp Edges where they were folded
    uint32_t part[64];
    for (int pass = 0; pass < 4; pass++) {
        bool fold = pass >= 2;
        mg_two_grids(&m, 3, 0.0f, fold, false);
        for (uint32_t v = 0; v < m.vert_count; v++) part[v] = v < 16 ? 0 : 1;
        MergeSeamOptions so;
        merge_seam_options_default(&so);
        so.weld.seams = pass % 2 == 1;
        so.weld.sharp_edges = fold;
        MergeStats st;
        uint32_t n = mesh_merge_seams(&m, part, &so, &st);
        CHECK(n == 4 && m.vert_count == 28 && m.face_count == 18, "costura %d: 4 vértices da borda soldados (%u)", pass, n);
        if (pass == 1) CHECK(mg_count_flag(&m, MESH_EDGE_SEAM) == 3, "manter seams: as 3 arestas soldadas viram seam (%u)",
                             mg_count_flag(&m, MESH_EDGE_SEAM));
        if (pass == 0) CHECK(mg_count_flag(&m, MESH_EDGE_SEAM | MESH_EDGE_SHARP) == 0, "sem opções: nada marcado");
        if (fold) CHECK(mg_count_flag(&m, MESH_EDGE_SHARP) == 3, "dobrada 90° com arestas vivas: a costura fica viva (%u)",
                        mg_count_flag(&m, MESH_EDGE_SHARP));
        mesh_free(&m);
    }
    // back to back: the normals disagree, the angle option keeps them apart
    mg_two_grids(&m, 2, -1.0f, false, true); // the second grid on top of the first, flipped
    for (uint32_t v = 0; v < m.vert_count; v++) part[v] = v < 9 ? 0 : 1;
    MergeSeamOptions so;
    merge_seam_options_default(&so);
    so.boundary_only = false;
    so.max_angle = TL_DEG2RAD(60.0f);
    uint32_t tgt[64];
    CHECK(mesh_merge_seams_plan(&m, part, &so, NULL, tgt, NULL) == 0, "costas com costas: ângulo de 60° não solda");
    so.max_angle = TL_PI;
    CHECK(mesh_merge_seams_plan(&m, part, &so, NULL, tgt, NULL) == 9, "sem ângulo: os 9 vértices coincidentes");
    mesh_free(&m);
    // UV Correct: a vertex merged into its neighbor: its corners read the UV map at the neighbor's place (Keep leaves
    // the merged vertex's own UV on some corners, as Blender)
    for (int mode = 0; mode < 2; mode++) {
        mg_two_grids(&m, 2, 5.0f, false, false); // the first grid alone matters: UV = (x / 2, y)
        uint32_t a = 5, b = 4;                    // (1, 0.5) into (0.5, 0.5)
        MergeOptions mo;
        merge_options_default(&mo);
        mesh_select_all(&m, false);
        m.vsel[a] = m.vsel[b] = true;
        mo.type = MERGE_AT_LAST;
        mo.last = b;
        mo.weld.uv = mode ? MERGE_UV_CORRECT : MERGE_UV_KEEP;
        int removed = mesh_merge_selected(&m, &mo, NULL);
        uint32_t right = 0, total = 0;
        for (uint32_t l = 0; l < m.loop_count; l++) {
            vec3 c = m.co[m.loops[l]];
            if (fabsf(c.x - 0.5f) > 1e-5f || fabsf(c.y - 0.5f) > 1e-5f) continue;
            total++;
            right += fabsf(m.uv[l][0] - 0.25f) < 1e-5f && fabsf(m.uv[l][1] - 0.5f) < 1e-5f;
        }
        if (mode) CHECK(removed == 1 && right == total && total == 4, "UV corrigida: os 4 cantos com a UV do lugar (%u de %u)", right, total);
        else CHECK(removed == 1 && right < total, "manter UVs: cantos com a UV do vértice juntado (%u de %u)", right, total);
        mesh_free(&m);
    }
    // mix weights
    mg_two_grids(&m, 1, 0.0f, false, false);
    int g = mesh_vgroup_add(&m, "G");
    for (uint32_t v = 0; v < m.vert_count; v++) m.vgroups[g].w[v] = v < 4 ? 0.0f : 1.0f;
    for (uint32_t v = 0; v < m.vert_count; v++) part[v] = v < 4 ? 0 : 1;
    MergeSeamOptions sj;
    merge_seam_options_default(&sj);
    sj.weld.mix_weights = true;
    mesh_merge_seams(&m, part, &sj, NULL);
    bool mix = m.vert_count == 6;
    for (uint32_t v = 0; v < m.vert_count && mix; v++)
        if (fabsf(m.co[v].x - 1.0f) < 1e-5f) mix = fabsf(m.vgroups[0].w[v] - 0.5f) < 1e-6f;
    CHECK(mix, "média dos pesos: os vértices da costura ficam com 0,5");
    mesh_free(&m);
}

static void test_merge_auto(void) {
    printf("Mesclar: Auto Merge (vértices, Dividir arestas e faces)\n");
    static Mesh m;
    // a quad and a triangle whose vertex lies on the middle of the quad's bottom edge
    mesh_reset(&m);
    mesh_add_vert(&m, v3(0, 0, 0));
    mesh_add_vert(&m, v3(2, 0, 0));
    mesh_add_vert(&m, v3(2, 2, 0));
    mesh_add_vert(&m, v3(0, 2, 0));
    mesh_add_vert(&m, v3(1.0002f, 0.0001f, 0)); // the triangle, selected (it was moved)
    mesh_add_vert(&m, v3(1.5f, -1, 0));
    mesh_add_vert(&m, v3(0.5f, -1, 0));
    uint32_t q[4] = { 0, 1, 2, 3 }, t[3] = { 4, 6, 5 };
    mesh_add_face(&m, q, 4);
    mesh_add_face(&m, t, 3);
    mesh_rebuild(&m);
    for (uint32_t v = 0; v < 7; v++) m.vsel[v] = v >= 4;
    MergeStats st;
    CHECK(mesh_auto_merge(&m, 0.001f, false, &st) == 0 && m.vert_count == 7, "sem dividir: nada a juntar");
    mesh_auto_merge(&m, 0.001f, true, &st);
    bool joined = st.edges_split == 1 && m.vert_count == 7 && m.face_count == 2 && m.face_size[0] == 5;
    CHECK(joined, "dividir: a aresta de baixo do quad recebe o vértice do triângulo (%u cortes, %u vértices, quad com %u)",
          st.edges_split, m.vert_count, m.face_size[0]);
    mesh_free(&m);
    // vertex onto vertex: the selected one merges into the unselected one, which stays where it is
    mg_two_grids(&m, 2, 0.0004f, false, false);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = v >= 9;
    uint32_t r = mesh_auto_merge(&m, 0.001f, false, &st);
    bool stay = r == 3 && m.vert_count == 15;
    for (uint32_t v = 0; v < m.vert_count && stay; v++)
        if (m.co[v].x > 0.99f && m.co[v].x < 1.0001f) stay = m.co[v].x == 1.0f;
    CHECK(stay, "vértices sobre vértices: os não selecionados não saem do lugar (%u)", r);
    mesh_free(&m);
    // an edge whose both ends land on a face's border cuts the face in two
    mesh_reset(&m);
    mesh_add_vert(&m, v3(0, 0, 0));
    mesh_add_vert(&m, v3(2, 0, 0));
    mesh_add_vert(&m, v3(2, 2, 0));
    mesh_add_vert(&m, v3(0, 2, 0));
    mesh_add_vert(&m, v3(1, 0.00005f, 0)); // a separate edge (a strip of one quad) laid across the face
    mesh_add_vert(&m, v3(1, 1.99995f, 0));
    mesh_add_vert(&m, v3(1, 2, 1));
    mesh_add_vert(&m, v3(1, 0, 1));
    uint32_t q2[4] = { 0, 1, 2, 3 }, w[4] = { 4, 7, 6, 5 };
    mesh_add_face(&m, q2, 4);
    mesh_add_face(&m, w, 4);
    mesh_rebuild(&m);
    for (uint32_t v = 0; v < 8; v++) m.vsel[v] = v >= 4;
    mesh_auto_merge(&m, 0.001f, true, &st);
    CHECK(st.edges_split == 2 && st.faces_cut == 1 && m.face_count == 3, "dividir faces: o quad cortado pela aresta (%u cortes, %u faces cortadas, %u faces)",
          st.edges_split, st.faces_cut, m.face_count);
    mesh_free(&m);
}

static void test_merge_join_weld(void) {
    printf("Mesclar: unir com solda das bordas, arquivo v31\n");
    static Scene s;
    scene_init_empty(&s);
    for (int k = 0; k < 2; k++) { // two planes (2 m), the second one 2 m to the right: their edges meet
        int o = scene_add_primitive(&s, PRIM_PLANE, v3(k * 2.0f, 0, 0));
        s.objects[o].selected = true;
    }
    s.active = 0;
    MergeSeamOptions so;
    merge_seam_options_default(&so);
    MergeJoinResult r;
    bool ok = scene_join_objects(&s, &so, &r);
    for (int i = 0; i < r.freed_count; i++) mesh_free(&s.meshes[r.freed[i]]);
    free(r.freed);
    const Mesh* m = &s.meshes[s.objects[0].mesh];
    CHECK(ok && s.object_count == 1 && r.welded == 2 && m->vert_count == 6 && m->face_count == 2,
          "dois planos unidos com a borda comum soldada (%u soldados, %u vértices)", r.welded, m->vert_count);
    s.auto_merge = true;
    s.auto_merge_split = true;
    s.auto_merge_dist = 0.0025f;
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    bool saved = scene_save_file(&s, &v, "tlender_test_merge.tlend", err, sizeof err);
    static Scene b;
    scene_init_empty(&b);
    bool loaded = saved && scene_load_file(&b, &v, "tlender_test_merge.tlend", err, sizeof err);
    CHECK(loaded && b.auto_merge && b.auto_merge_split && fabsf(b.auto_merge_dist - 0.0025f) < 1e-7f,
          "Auto Merge salvo na cena (.tlend v31) %s", err);
    scene_clear(&b);
    scene_clear(&s);
    remove("tlender_test_merge.tlend");
}

// --- Bench --------------------------------------------------------------------------------------------------------

// A grid of side x side quads, twice (the copy on top, moved by less than the distance): Merge by Distance welds it
// back to one. tools/merge_bench.py does the same in Blender.
static int bench_merge(int argc, char** argv) {
    int side = argc > 2 ? atoi(argv[2]) : 708; // 2 x 709^2 = 1 M vertices
    static Mesh m;
    mesh_reset(&m);
    for (int copy = 0; copy < 2; copy++) {
        uint32_t base = m.vert_count;
        for (int j = 0; j <= side; j++)
            for (int i = 0; i <= side; i++)
                mesh_add_vert(&m, v3((float)i / side + copy * 0.00003f, (float)j / side, 0.05f * sinf(i * 0.1f + j * 0.07f)));
        for (int j = 0; j < side; j++)
            for (int i = 0; i < side; i++) {
                uint32_t q[4] = { base + (uint32_t)(j * (side + 1) + i), base + (uint32_t)(j * (side + 1) + i + 1),
                                  base + (uint32_t)((j + 1) * (side + 1) + i + 1), base + (uint32_t)((j + 1) * (side + 1) + i) };
                mesh_add_face(&m, q, 4);
            }
    }
    mesh_rebuild(&m);
    printf("bench-merge: %u vértices, %u faces (%d threads)\n", m.vert_count, m.face_count, tl_pool_threads());
    for (int order = 0; order < 2; order++) {
        static Mesh c;
        mesh_copy(&c, &m);
        mesh_select_all(&c, true);
        MergeDistOptions o;
        merge_dist_options_default(&o);
        o.order = (uint8_t)order;
        double t0 = tl_time_seconds();
        uint32_t* tgt = malloc(sizeof *tgt * c.vert_count);
        vec3* fin = malloc(sizeof *fin * c.vert_count);
        uint32_t n = mesh_merge_by_distance_plan(&c, &o, NULL, tgt, fin);
        double t1 = tl_time_seconds();
        MergeStats st;
        mesh_weld(&c, tgt, fin, &o.weld, &st);
        double t2 = tl_time_seconds();
        printf("  ordem %s: %u removidos, busca %.1f ms, solda %.1f ms (total %.1f ms), %u vértices / %u faces\n",
               order ? "do Blender" : "por índice", n, (t1 - t0) * 1000.0, (t2 - t1) * 1000.0, (t2 - t0) * 1000.0,
               c.vert_count, c.face_count);
        free(tgt);
        free(fin);
        mesh_free(&c);
    }
    // the modal: the distance changes every frame on the same points (a finder kept)
    {
        mesh_select_all(&m, true);
        MergeVertexSet vs;
        merge_vertex_set_dist(&vs, &m, false);
        MergeFinder* f = merge_finder_new(2.0f);
        uint32_t* tgt = malloc(sizeof *tgt * m.vert_count);
        vec3* fin = malloc(sizeof *fin * m.vert_count);
        double worst = 0.0, total = 0.0, first = 0.0;
        int frames = 60;
        for (int k = 0; k < frames; k++) {
            float d = 0.00002f + 0.00004f * (float)k / frames; // up and over the copy's offset
            double t0 = tl_time_seconds();
            merge_vertex_set_solve(&vs, &m, f, d, MERGE_ORDER_INDEX, true, tgt, fin); // as the app's modal
            double ms = (tl_time_seconds() - t0) * 1000.0;
            if (k == 0) {
                first = ms;
            } else {
                total += ms;
                worst = ms > worst ? ms : worst;
            }
        }
        printf("  prévia do modal: 1º quadro %.1f ms (grade e pares), depois %.2f ms por quadro (pior %.2f)\n",
               first, total / (frames - 1), worst);
        free(tgt);
        free(fin);
        merge_finder_free(f);
        merge_vertex_set_free(&vs);
    }
    // Auto Merge after moving 1000 vertices of the copy onto the first grid (the rest unselected)
    {
        static Mesh c;
        mesh_copy(&c, &m);
        mesh_select_all(&c, false);
        uint32_t half = c.vert_count / 2;
        for (uint32_t v = half; v < half + 1000; v++) c.vsel[v] = true;
        MergeStats st;
        double t0 = tl_time_seconds();
        uint32_t n = mesh_auto_merge(&c, 0.001f, false, &st);
        printf("  Auto Merge de 1000 vértices selecionados: %u juntados em %.1f ms\n", n, (tl_time_seconds() - t0) * 1000.0);
        mesh_free(&c);
    }
    // At Center of 4 vertices in the big mesh: the cost of a small weld
    {
        static Mesh c;
        mesh_copy(&c, &m);
        mesh_select_all(&c, false);
        for (uint32_t v = 0; v < 4; v++) c.vsel[v] = true;
        MergeOptions o;
        merge_options_default(&o);
        MergeStats st;
        double t0 = tl_time_seconds();
        int n = mesh_merge_selected(&c, &o, &st);
        printf("  No centro de 4 vértices: %d removidos em %.1f ms\n", n, (tl_time_seconds() - t0) * 1000.0);
        mesh_free(&c);
    }
    mesh_free(&m);
    // Join of 8 grids side by side (each a quarter of the bench grid), the seams welded
    {
        static Scene s;
        scene_init_empty(&s);
        int gs = side / 2;
        for (int k = 0; k < 8; k++) {
            int mi = scene_alloc_mesh(&s);
            Mesh* g = &s.meshes[mi];
            g->refcount = 1;
            for (int j = 0; j <= gs; j++)
                for (int i = 0; i <= gs; i++) mesh_add_vert(g, v3((float)i / gs, (float)j / gs, 0.0f));
            for (int j = 0; j < gs; j++)
                for (int i = 0; i < gs; i++) {
                    uint32_t q[4] = { (uint32_t)(j * (gs + 1) + i), (uint32_t)(j * (gs + 1) + i + 1),
                                      (uint32_t)((j + 1) * (gs + 1) + i + 1), (uint32_t)((j + 1) * (gs + 1) + i) };
                    mesh_add_face(g, q, 4);
                }
            mesh_rebuild(g);
            Object* o = scene_new_object(&s, OBJ_MESH, "Grid", v3((float)k, 0, 0));
            o->mesh = mi;
            o->selected = true;
        }
        s.active = 0;
        MergeSeamOptions so;
        merge_seam_options_default(&so);
        MergeJoinResult r;
        double t0 = tl_time_seconds();
        scene_join_objects(&s, &so, &r);
        double t1 = tl_time_seconds();
        const Mesh* j = &s.meshes[s.objects[0].mesh];
        printf("  Unir 8 grades soldando as costuras: %u vértices, %u faces, %u soldados em %.1f ms\n", j->vert_count,
               j->face_count, r.welded, (t1 - t0) * 1000.0);
        for (int i = 0; i < r.freed_count; i++) mesh_free(&s.meshes[r.freed[i]]);
        free(r.freed);
        scene_clear(&s);
    }
    return 0;
}

static int test_merge_main(int argc, char** argv) {
    const char* mode = argv[1];
    if (strcmp(mode, "bench-merge") == 0) return bench_merge(argc, argv);
    bool all = strcmp(mode, "merge") == 0;
    if (all || strcmp(mode, "merge-ref") == 0) {
        test_merge_blender();
        test_join_blender();
    }
    if (all) {
        test_merge_finder();
        test_merge_weld_options();
        test_merge_auto();
        test_merge_join_weld();
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

static void test_merge_all(void) {
    test_merge_blender();
    test_join_blender();
    test_merge_finder();
    test_merge_weld_options();
    test_merge_auto();
    test_merge_join_weld();
}

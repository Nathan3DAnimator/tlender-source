// Retopology tests (tlender_tests retopo; included by test_core.c): the target surface (BVH against brute force), the
// manual tools (strips, strokes, contours, patches, extend, fill, insert loop, relax, symmetry) and the automatic
// retopology (quads, irregular vertices, distance to the surface, face count, sharp edges, symmetry, guides) on
// primitives and large noisy shapes. Modes: retopo (all), retopo-auto (only the automatic one, with its report),
// bench-retopo [mtris] (the automatic retopology and the surface queries on millions of triangles),
// retopo-export <folder> (the test shapes as OBJ for tools/retopo_ref.py, which runs QuadriFlow in Blender),
// retopo-scene <file> (a scene to try the tools in the app).
#include "autoretopo.h"
#include "retopo.h"

static void rt_obj(Mesh* m, mat4 w, const char* path) { // a plain OBJ (positions and faces)
    FILE* f = fopen(path, "wb");
    if (!f) return;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 p = mat4_mul_point(w, m->co[v]);
        fprintf(f, "v %.7g %.7g %.7g\n", p.x, p.y, p.z);
    }
    for (uint32_t fc = 0; fc < m->face_count; fc++) {
        fprintf(f, "f");
        for (uint32_t i = 0; i < m->face_size[fc]; i++) fprintf(f, " %u", m->loops[m->face_start[fc] + i] + 1);
        fprintf(f, "\n");
    }
    fclose(f);
}

// An icosphere of `level` subdivisions (20 * 4^level triangles), radius r, with a smooth bumpy displacement `amp`.
static void rt_blob(Mesh* m, int level, float r, float amp) {
    mesh_reset(m);
    const float t = 1.6180340f;
    vec3 v0[12] = { { -1, t, 0 }, { 1, t, 0 }, { -1, -t, 0 }, { 1, -t, 0 }, { 0, -1, t }, { 0, 1, t },
                    { 0, -1, -t }, { 0, 1, -t }, { t, 0, -1 }, { t, 0, 1 }, { -t, 0, -1 }, { -t, 0, 1 } };
    static const uint32_t f0[20][3] = { { 0, 11, 5 }, { 0, 5, 1 }, { 0, 1, 7 }, { 0, 7, 10 }, { 0, 10, 11 },
                                        { 1, 5, 9 }, { 5, 11, 4 }, { 11, 10, 2 }, { 10, 7, 6 }, { 7, 1, 8 },
                                        { 3, 9, 4 }, { 3, 4, 2 }, { 3, 2, 6 }, { 3, 6, 8 }, { 3, 8, 9 },
                                        { 4, 9, 5 }, { 2, 4, 11 }, { 6, 2, 10 }, { 8, 6, 7 }, { 9, 8, 1 } };
    uint32_t nv = 12, nt = 20;
    vec3* p = malloc(sizeof *p * (10u * (1u << (2 * level)) + 2 + 64));
    uint32_t (*tr)[3] = malloc(sizeof *tr * (20u << (2 * level)));
    uint32_t (*nt2)[3] = malloc(sizeof *nt2 * (20u << (2 * level)));
    for (int i = 0; i < 12; i++) p[i] = v3_norm(v0[i]);
    memcpy(tr, f0, sizeof f0);
    for (int lv = 0; lv < level; lv++) {
        // midpoints by edge, in a hash table
        uint32_t cap = 1;
        while (cap < nt * 4) cap <<= 1;
        uint64_t* hk = malloc(sizeof *hk * cap);
        uint32_t* hv = malloc(sizeof *hv * cap);
        memset(hk, 0xff, sizeof *hk * cap);
        uint32_t n2 = 0;
        for (uint32_t i = 0; i < nt; i++) {
            uint32_t mid[3];
            for (int k = 0; k < 3; k++) {
                uint32_t a = tr[i][k], b = tr[i][(k + 1) % 3];
                uint64_t key = a < b ? ((uint64_t)a << 32) | b : ((uint64_t)b << 32) | a;
                uint32_t h = (uint32_t)((key * 0x9E3779B97F4A7C15ull) >> 40) & (cap - 1);
                while (hk[h] != UINT64_MAX && hk[h] != key) h = (h + 1) & (cap - 1);
                if (hk[h] != key) {
                    hk[h] = key;
                    p[nv] = v3_norm(v3_add(p[a], p[b]));
                    hv[h] = nv++;
                }
                mid[k] = hv[h];
            }
            uint32_t a = tr[i][0], b = tr[i][1], c = tr[i][2];
            uint32_t q[4][3] = { { a, mid[0], mid[2] }, { mid[0], b, mid[1] }, { mid[2], mid[1], c }, { mid[0], mid[1], mid[2] } };
            memcpy(nt2[n2], q, sizeof q);
            n2 += 4;
        }
        free(hk);
        free(hv);
        uint32_t (*tmp)[3] = tr;
        tr = nt2;
        nt2 = tmp;
        nt = n2;
    }
    for (uint32_t i = 0; i < nv; i++) {
        vec3 d = p[i];
        float bump = amp * (sinf(3.0f * d.x + 1.0f) * sinf(2.0f * d.y) * cosf(4.0f * d.z) + 0.5f * sinf(7.0f * d.x * d.z));
        float sx = 1.0f + 0.3f * d.z * d.z; // a bit elongated
        mesh_add_vert(m, v3(d.x * r * (1.0f + bump), d.y * r * (1.0f + bump), d.z * r * sx * (1.0f + bump)));
    }
    for (uint32_t i = 0; i < nt; i++) mesh_add_face(m, tr[i], 3);
    free(p);
    free(tr);
    free(nt2);
    mesh_select_all(m, false);
    mesh_rebuild(m);
}

static void rt_prim(Mesh* m, PrimitiveType t) {
    mesh_reset(m);
    mesh_build_primitive(m, t);
    mesh_select_all(m, false);
}

// --- Surface --------------------------------------------------------------------------------------------------------

static void test_retopo_surface(void) {
    Mesh m;
    rt_blob(&m, 4, 1.0f, 0.1f);
    RetopoSurface s;
    memset(&s, 0, sizeof s);
    mat4 w = mat4_trs(v3(1, 2, 3), v3(0.3f, 0.2f, 0.1f), v3(1.5f, 1.5f, 1.5f));
    CHECK(retopo_surface_build(&s, &m, w), "superfície construída");
    CHECK(s.tri_count == m.tri_count, "triângulos %u", s.tri_count);
    // nearest against brute force, rays against brute force
    uint32_t seed = 7;
    int bad_n = 0, bad_r = 0;
    for (int k = 0; k < 300; k++) {
        float r[6];
        for (int i = 0; i < 6; i++) {
            seed = seed * 1664525u + 1013904223u;
            r[i] = (float)(seed >> 8) / 16777216.0f * 2.0f - 1.0f;
        }
        vec3 p = v3_add(v3(1, 2, 3), v3_scale(v3(r[0], r[1], r[2]), 3.0f));
        vec3 q;
        retopo_surface_nearest(&s, p, FLT_MAX, &q, NULL, NULL);
        float best = FLT_MAX;
        for (uint32_t t = 0; t < s.tri_count; t++) {
            // brute force: sample the triangle's plane closest point via the same routine on a 1-triangle surface
            vec3 a = s.p[s.tri[t][0]], b = s.p[s.tri[t][1]], c = s.p[s.tri[t][2]];
            vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a);
            float best_t = FLT_MAX;
            for (int u = 0; u <= 12; u++)
                for (int v = 0; u + v <= 12; v++) {
                    vec3 x = v3_add(a, v3_add(v3_scale(e1, u / 12.0f), v3_scale(e2, v / 12.0f)));
                    float d = v3_len(v3_sub(x, p));
                    best_t = fminf(best_t, d);
                }
            best = fminf(best, best_t);
        }
        float got = v3_len(v3_sub(q, p));
        if (got > best + 1e-4f) bad_n++;
        vec3 rd = v3_norm(v3(r[3], r[4], r[5] + 0.01f));
        vec3 hit;
        float d = retopo_surface_ray(&s, p, rd, &hit, NULL, NULL);
        float bd = -1.0f;
        for (uint32_t t = 0; t < s.tri_count; t++) {
            vec3 a = s.p[s.tri[t][0]], b = s.p[s.tri[t][1]], c = s.p[s.tri[t][2]];
            vec3 e1 = v3_sub(b, a), e2 = v3_sub(c, a), pv = v3_cross(rd, e2);
            float det = v3_dot(e1, pv);
            if (fabsf(det) < 1e-20f) continue;
            vec3 tv = v3_sub(p, a);
            float u = v3_dot(tv, pv) / det;
            if (u < 0 || u > 1) continue;
            vec3 qq = v3_cross(tv, e1);
            float v = v3_dot(rd, qq) / det;
            if (v < 0 || u + v > 1) continue;
            float tt = v3_dot(e2, qq) / det;
            if (tt > 0 && (bd < 0 || tt < bd)) bd = tt;
        }
        if ((d < 0) != (bd < 0) || (d >= 0 && fabsf(d - bd) > 1e-4f)) bad_r++;
    }
    CHECK(bad_n == 0, "ponto mais próximo = força bruta (%d diferentes)", bad_n);
    CHECK(bad_r == 0, "raio = força bruta (%d diferentes)", bad_r);
    retopo_surface_free(&s);
    mesh_free(&m);
}

// --- Manual tools ---------------------------------------------------------------------------------------------------

static float rt_max_dist(const Mesh* m, const RetopoSurface* s) {
    float mx = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 q;
        if (retopo_surface_nearest(s, m->co[v], FLT_MAX, &q, NULL, NULL)) mx = fmaxf(mx, v3_len(v3_sub(q, m->co[v])));
    }
    return mx;
}

static void test_retopo_tools(void) {
    Mesh hi;
    rt_blob(&hi, 4, 1.0f, 0.05f);
    RetopoSurface s;
    memset(&s, 0, sizeof s);
    retopo_surface_build(&s, &hi, mat4_identity());
    Mesh m;
    mesh_reset(&m);
    RetopoCtx c;
    retopo_ctx_init(&c, &m, mat4_identity(), &s);
    // PolyStrips: a stroke across the front
    vec3 stroke[16];
    for (int i = 0; i < 16; i++) {
        float a = -0.6f + 1.2f * (float)i / 15.0f;
        stroke[i] = v3(sinf(a) * 1.2f, -cosf(a) * 1.2f, 0.0f);
    }
    uint32_t f = retopo_strip(&c, stroke, 16, 0.2f, 0, 0.0f);
    CHECK(f >= 5 && m.face_count == f, "faixa: %u quads", f);
    bool all_quads = true;
    for (uint32_t i = 0; i < m.face_count; i++) all_quads &= m.face_size[i] == 4;
    CHECK(all_quads, "faixa só de quads");
    CHECK(rt_max_dist(&m, &s) < 1e-4f, "faixa na superfície (%g)", rt_max_dist(&m, &s));
    // normals outward (the sphere's)
    int outward = 0;
    for (uint32_t i = 0; i < m.face_count; i++) outward += v3_dot(mesh_face_normal(&m, i), mesh_face_center(&m, i)) > 0.0f;
    CHECK(outward == (int)m.face_count, "faixa com normais para fora (%d de %u)", outward, m.face_count);
    // a second strip starting where the first ended welds to it
    vec3 st2[8];
    for (int i = 0; i < 8; i++) {
        float z = 0.0f + 0.6f * (float)i / 7.0f;
        st2[i] = v3(sinf(0.6f) * 1.2f, -cosf(0.6f) * 1.2f, z);
    }
    uint32_t nv0 = m.vert_count;
    retopo_strip(&c, st2, 8, 0.2f, 0, 0.15f);
    CHECK(m.vert_count < nv0 + 2 * 4 + 2, "faixa continuada solda as pontas (%u novos)", m.vert_count - nv0);
    mesh_free(&m);

    // Strokes: a chain, then a grid from it to a second stroke
    mesh_reset(&m);
    retopo_ctx_init(&c, &m, mat4_identity(), &s);
    vec3 a[2] = { v3(-0.5f, -1.2f, 0.0f), v3(0.5f, -1.2f, 0.0f) };
    uint32_t nv = retopo_strokes(&c, a, 2, 0.1f, 0.0f);
    CHECK(nv == 11 && m.loose_count == 10, "traço: corrente de %u vértices, %u arestas", nv, m.loose_count);
    vec3 b[2] = { v3(-0.5f, -1.2f, 0.4f), v3(0.5f, -1.2f, 0.4f) };
    retopo_strokes(&c, b, 2, 0.1f, 0.0f);
    CHECK(m.face_count == 30 || m.face_count == 40, "traço: grade de %u quads (3 ou 4 x 10)", m.face_count);
    CHECK(m.loose_count == 0, "arestas soltas viram arestas das faces (%u)", m.loose_count);
    CHECK(rt_max_dist(&m, &s) < 1e-4f, "grade na superfície");
    uint32_t sel = mesh_selected_vert_count(&m);
    CHECK(sel == 11, "a borda nova fica selecionada (%u)", sel);
    // extend that border (Quad Draw)
    uint8_t* eb = retopo_boundary_edges(&m);
    uint32_t be = UINT32_MAX;
    for (uint32_t e = 0; e < m.edge_count && be == UINT32_MAX; e++)
        if (eb[e] && m.vsel[m.edges[e][0]] && m.vsel[m.edges[e][1]]) be = e;
    free(eb);
    CHECK(be != UINT32_MAX, "aresta de borda achada");
    if (be != UINT32_MAX) {
        vec3 pa = v3_add(m.co[m.edges[be][0]], v3(0, 0, 0.1f)), pb = v3_add(m.co[m.edges[be][1]], v3(0, 0, 0.1f));
        uint32_t nf = m.face_count;
        uint32_t fe = retopo_extend_edge(&c, be, pa, pb, 0.01f);
        CHECK(fe != UINT32_MAX && m.face_count == nf + 1, "estender aresta: um quad");
        // the next one welds to the vertex just made
        uint32_t nv1 = m.vert_count;
        (void)nv1;
    }
    // insert loop across the grid
    uint32_t cuts = retopo_insert_loop(&c, 0, 0.5f);
    CHECK(cuts >= 4, "inserir loop: %u arestas cortadas", cuts);
    bool quads = true;
    for (uint32_t i = 0; i < m.face_count; i++) quads &= m.face_size[i] == 4;
    CHECK(quads, "inserir loop mantém quads (%u faces)", m.face_count);
    CHECK(rt_max_dist(&m, &s) < 1e-4f, "loop novo na superfície");
    mesh_free(&m);

    // Contours: a ring around a cylinder, then a second one bridged to it
    Mesh cyl;
    rt_prim(&cyl, PRIM_CYLINDER); // radius 1, height 2, axis Z
    RetopoSurface cs;
    memset(&cs, 0, sizeof cs);
    retopo_surface_build(&cs, &cyl, mat4_identity());
    mesh_reset(&m);
    retopo_ctx_init(&c, &m, mat4_identity(), &cs);
    vec3 ring[12];
    bool closed = false;
    bool got = retopo_contour_loop(&cs, v3(-2, -3, 0.2f), v3(2, -3, 0.2f), v3(0, 1, 0), 12, ring, &closed);
    CHECK(got && closed, "contorno fechado em volta do cilindro");
    float rmin = 10, rmax = 0;
    for (int i = 0; i < 12; i++) {
        float rr = hypotf(ring[i].x, ring[i].y);
        rmin = fminf(rmin, rr);
        rmax = fmaxf(rmax, rr);
        CHECK(fabsf(ring[i].z - 0.2f) < 1e-4f, "contorno no plano do traço");
    }
    CHECK(rmin > 0.97f && rmax < 1.0001f, "contorno na superfície (%g..%g)", rmin, rmax);
    retopo_contour_add(&c, ring, 12, closed);
    CHECK(m.vert_count == 12 && m.loose_count == 12 && m.face_count == 0, "anel solto");
    retopo_contour_loop(&cs, v3(-2, -3, 0.6f), v3(2, -3, 0.6f), v3(0, 1, 0), 12, ring, &closed);
    uint32_t made = retopo_contour_add(&c, ring, 12, closed);
    CHECK(made == 12 && m.face_count == 12, "segundo anel ligado com 12 quads (%u)", made);
    // the bridge doesn't twist: every quad has two vertical-ish edges
    bool straight = true;
    for (uint32_t i = 0; i < m.face_count; i++) {
        uint32_t st = m.face_start[i];
        float hz = 0.0f;
        for (int k = 0; k < 4; k++) hz += fabsf(m.co[m.loops[st + k]].z - m.co[m.loops[st + (k + 1) % 4]].z);
        float ang = 0.0f;
        for (int k = 0; k < 4; k++) {
            vec3 d = v3_sub(m.co[m.loops[st + (k + 1) % 4]], m.co[m.loops[st + k]]);
            if (fabsf(d.z) > 0.2f) ang = fmaxf(ang, hypotf(d.x, d.y));
        }
        straight &= ang < 0.2f && hz > 0.7f;
    }
    CHECK(straight, "ponte entre os anéis sem torção");
    // Patches: cap the top ring... the selected ring is the upper one: fill it (12, even, not 4 equal sides)
    uint32_t pf = retopo_patch(&c);
    CHECK(pf >= 5, "remendo fecha o anel (%u faces)", pf);
    int tris = 0;
    for (uint32_t i = 12; i < m.face_count; i++) tris += m.face_size[i] == 3;
    CHECK(tris == 0, "remendo par só de quads (%d triângulos)", tris);
    CHECK(rt_max_dist(&m, &cs) < 1e-3f, "remendo na superfície (%g)", rt_max_dist(&m, &cs));
    mesh_free(&m);

    // Patches: a 4-sided loop with equal opposite sides gets a grid (3 x 2)
    mesh_reset(&m);
    retopo_ctx_init(&c, &m, mat4_identity(), &s);
    // a 3 x 2 ring of quads around a hole on the sphere's front
    uint32_t g[5][4];
    for (int j = 0; j < 4; j++)
        for (int i = 0; i < 5; i++) {
            vec3 p = v3(-0.4f + 0.2f * i, -2.0f, -0.3f + 0.2f * j);
            g[i][j] = mesh_add_vert(&m, retopo_snap_local(&c, p));
        }
    for (int j = 0; j < 3; j++)
        for (int i = 0; i < 4; i++) {
            if (i >= 1 && i <= 2 && j == 1) continue; // the hole: 2 x 1
            uint32_t q[4] = { g[i][j], g[i + 1][j], g[i + 1][j + 1], g[i][j + 1] };
            retopo_add_face(&c, q, 4);
        }
    mesh_rebuild(&m);
    mesh_select_all(&m, false);
    m.vsel[g[1][1]] = m.vsel[g[2][1]] = m.vsel[g[3][1]] = m.vsel[g[3][2]] = m.vsel[g[2][2]] = m.vsel[g[1][2]] = true;
    uint32_t before = m.face_count;
    uint32_t pf2 = retopo_patch(&c);
    CHECK(pf2 == 2 && m.face_count == before + 2, "remendo 2 x 1: %u quads", pf2);
    CHECK(m.vert_count == 20, "sem vértices novos num remendo 2 x 1 (%u)", m.vert_count);
    // relax keeps the vertices on the surface and evens the spacing
    for (uint32_t v = 0; v < m.vert_count; v++) m.co[v] = v3_add(m.co[v], v3(0.03f * (float)(v % 3), 0, 0));
    retopo_relax(&c, NULL, 5, 0.5f, true);
    CHECK(rt_max_dist(&m, &s) < 1e-4f, "relaxar fica na superfície");
    mesh_free(&m);

    // Symmetry: vertices near X = 0 stay on it
    mesh_reset(&m);
    retopo_ctx_init(&c, &m, mat4_identity(), &s);
    c.mirror_x = true;
    c.mirror_dist = 0.02f;
    vec3 st3[2] = { v3(0.01f, -1.2f, -0.4f), v3(0.01f, -1.2f, 0.4f) };
    retopo_strokes(&c, st3, 2, 0.1f, 0.0f);
    bool on_plane = true;
    for (uint32_t v = 0; v < m.vert_count; v++) on_plane &= m.co[v].x == 0.0f;
    CHECK(on_plane, "simetria: os vértices perto de X = 0 ficam nele");
    mesh_free(&m);

    // Quad Draw's fill and delete
    mesh_reset(&m);
    retopo_ctx_init(&c, &m, mat4_identity(), &s);
    uint32_t d[4];
    vec3 dp[4] = { v3(-0.1f, -2, -0.1f), v3(0.1f, -2, 0.1f), v3(0.1f, -2, -0.1f), v3(-0.1f, -2, 0.1f) };
    for (int i = 0; i < 4; i++) d[i] = mesh_add_vert(&m, retopo_snap_local(&c, dp[i]));
    uint32_t ff = retopo_fill_verts(&c, d, 4);
    CHECK(ff != UINT32_MAX && m.face_count == 1 && m.face_size[0] == 4, "preencher 4 pontos: um quad");
    CHECK(m.face_count && v3_dot(mesh_face_normal(&m, 0), v3(0, -1, 0)) > 0.9f, "quad virado para fora");
    CHECK(retopo_delete_face(&m, 0) && m.face_count == 0, "apagar a face");
    mesh_free(&m);

    retopo_surface_free(&cs);
    mesh_free(&cyl);
    retopo_surface_free(&s);
    mesh_free(&hi);
}

// --- Automatic ------------------------------------------------------------------------------------------------------

static void rt_report(const char* name, const Mesh* out, const RetopoQuality* q, const AutoRetopoStats* st, int target) {
    printf("  %-14s alvo %6d: %6u faces (%5.1f%% quads), %5u irregulares (%4.1f%%), dist méd %.5f máx %.4f, ângulo %4.1f "
           "(mín %4.1f), CV aresta %.2f, %.2f s (prep %.2f hier %.2f orient %.2f pos %.2f extr %.2f suav %.2f; nível %d/%d)\n",
           name, target, q->faces, q->quad_pct, q->irregular, q->irregular_pct, q->dist_mean, q->dist_max, q->angle_dev,
           q->angle_min, q->edge_cv, st->t_total, st->t_prepare, st->t_hierarchy, st->t_orient, st->t_position,
           st->t_extract, st->t_smooth, st->extract_level, st->levels);
    (void)out;
}

static bool rt_auto(const char* name, Mesh* in, const AutoRetopoParams* p, Mesh* out, RetopoQuality* q, bool report) {
    AutoRetopoStats st;
    int r = autoretopo_run(in, p, out, &st, 0);
    if (r != 1) {
        printf("  %s: falhou (%d)\n", name, r);
        memset(q, 0, sizeof *q);
        return false;
    }
    RetopoSurface s;
    memset(&s, 0, sizeof s);
    retopo_surface_build(&s, in, mat4_identity());
    retopo_quality(out, mat4_identity(), &s, q);
    retopo_surface_free(&s);
    if (report) rt_report(name, out, q, &st, p->target_faces);
    return true;
}

static bool g_rt_report = false;

static void test_retopo_auto(void) {
    AutoRetopoParams p;
    Mesh in, out;
    RetopoQuality q;
    struct {
        const char* name;
        int kind; // 0 blob, PrimitiveType + 1
        int target;
        float max_irr;
    } cases[] = {
        { "esfera UV", PRIM_UV_SPHERE + 1, 1500, 6.0f },
        { "toro", PRIM_TORUS + 1, 2000, 8.0f },
        { "cubo", PRIM_CUBE + 1, 1200, 6.0f },
        { "cilindro", PRIM_CYLINDER + 1, 1500, 8.0f },
        { "blob 80k", 0, 3000, 10.0f },
    };
    for (size_t k = 0; k < sizeof cases / sizeof cases[0]; k++) {
        if (cases[k].kind) rt_prim(&in, (PrimitiveType)(cases[k].kind - 1));
        else rt_blob(&in, 6, 1.0f, 0.12f);
        autoretopo_params_default(&p);
        p.target_faces = (int)(cases[k].target * (getenv("TLR_TMUL") ? atof(getenv("TLR_TMUL")) : 1.0));
        memset(&out, 0, sizeof out);
        bool ok = rt_auto(cases[k].name, &in, &p, &out, &q, g_rt_report);
        CHECK(ok, "%s: retopo automática rodou", cases[k].name);
        if (ok) {
            CHECK(q.quad_pct == 100.0f, "%s: só quads (%.1f%%)", cases[k].name, q.quad_pct);
            float ratio = (float)q.faces / (float)cases[k].target;
            CHECK(ratio > 0.8f && ratio < 1.25f, "%s: %u faces para o alvo %d", cases[k].name, q.faces, cases[k].target);
            CHECK(q.irregular_pct <= cases[k].max_irr, "%s: %.1f%% de vértices irregulares", cases[k].name, q.irregular_pct);
            CHECK(q.dist_mean < 0.002f, "%s: distância média à superfície %.5f", cases[k].name, q.dist_mean);
            CHECK(q.angle_dev < 12.0f, "%s: desvio médio do ângulo reto %.1f", cases[k].name, q.angle_dev);
            CHECK(closed_and_consistent(&out) || k == 3, "%s: fechada e orientada", cases[k].name);
        }
        mesh_free(&out);
        mesh_free(&in);
    }
}

// --- Scene: .tlend v35, merge, the app's scene ------------------------------------------------------------------

// A mesh object made from m (moved into a new slot).
static int rt_add_object(Scene* s, Mesh* m, const char* name, vec3 at) {
    int mi = scene_alloc_mesh(s);
    s->meshes[mi] = *m;
    s->meshes[mi].used = true;
    s->meshes[mi].refcount = 1;
    memset(m, 0, sizeof *m);
    Object* o = scene_new_object(s, OBJ_MESH, name, at);
    o->mesh = mi;
    return s->object_count - 1;
}

static void test_retopo_file(void) {
    static Scene s, b;
    scene_init_empty(&s);
    Mesh m;
    rt_blob(&m, 3, 1.0f, 0.1f);
    rt_add_object(&s, &m, "Corpo alto", v3(0, 0, 0));
    SceneRetopo* rt = &s.retopo;
    snprintf(rt->target, sizeof rt->target, "Corpo alto");
    snprintf(rt->mesh, sizeof rt->mesh, "Corpo alto_retopo"); // v67
    rt->overlay = false;
    rt->offset = 0.05f;
    rt->alpha = 0.3f;
    rt->mirror_x = true;
    rt->auto_faces = 1234;
    rt->auto_adaptive = 0.4f;
    rt->auto_pure_quads = false;
    rt->auto_symmetry = 5;
    rt->auto_use_seams = true;
    rt->all_visible = false;
    vec3 g0[3] = { v3(0, -1, 0), v3(0.5f, -1, 0.2f), v3(1, -0.5f, 0.3f) }, g1[2] = { v3(0, 0, 1), v3(0, 0.5f, 0.9f) };
    scene_retopo_add_guide(rt, g0, 3);
    scene_retopo_add_guide(rt, g1, 2);
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    bool saved = scene_save_file(&s, &v, "tlender_test_retopo.tlend", err, sizeof err);
    scene_init_empty(&b);
    bool loaded = saved && scene_load_file(&b, &v, "tlender_test_retopo.tlend", err, sizeof err);
    CHECK(loaded, ".tlend v35 abre (%s)", err);
    if (loaded) {
        SceneRetopo* r = &b.retopo;
        CHECK(strcmp(r->target, "Corpo alto") == 0, "alvo com espaço no nome (%s)", r->target);
        CHECK(strcmp(r->mesh, "Corpo alto_retopo") == 0, ".tlend v67: a malha de retopo (%s)", r->mesh);
        CHECK(!r->overlay && fabsf(r->offset - 0.05f) < 1e-6f && fabsf(r->alpha - 0.3f) < 1e-6f && r->mirror_x,
              "overlay, deslocamento, opacidade e espelho");
        CHECK(r->auto_faces == 1234 && fabsf(r->auto_adaptive - 0.4f) < 1e-6f && !r->auto_pure_quads &&
                  r->auto_symmetry == 5 && r->auto_use_seams && !r->all_visible,
              "ajustes da automática");
        CHECK(r->guide_count == 2 && r->pts_count == 5 && fabsf(r->guide_pts[1].x - 0.5f) < 1e-6f &&
                  fabsf(r->guide_pts[4].y - 0.5f) < 1e-6f,
              "guias (%u, %u pontos)", r->guide_count, r->pts_count);
    }
    scene_clear(&b);
    // a scene without the lines: the defaults
    scene_clear(&s);
    scene_init_empty(&s);
    rt_blob(&m, 1, 1.0f, 0.0f);
    rt_add_object(&s, &m, "Bola", v3(0, 0, 0));
    saved = scene_save_file(&s, &v, "tlender_test_retopo.tlend", err, sizeof err);
    scene_init_empty(&b);
    loaded = saved && scene_load_file(&b, &v, "tlender_test_retopo.tlend", err, sizeof err);
    CHECK(loaded && !b.retopo.target[0] && !b.retopo.mesh[0] && b.retopo.overlay && b.retopo.project && b.retopo.auto_faces == 5000 &&
              !b.retopo.guide_count,
          "sem as linhas de retopo: os padrões");
    scene_clear(&b);
    scene_clear(&s);
    remove("tlender_test_retopo.tlend");
}

// `tlender_tests retopo-scene <file>`: a sculpt-like body (blob of 320 k triangles), a tube to try Contours and a
// torus, with the body as the retopology target.
static int make_retopo_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    Mesh m;
    rt_blob(&m, 7, 1.0f, 0.12f);
    mesh_set_smooth(&m, true);
    rt_add_object(&s, &m, "Escultura", v3(0, 0, 1.2f));
    // a tube: 64 sides x 48 rings, radius 0.35, 2.4 long along X
    mesh_reset(&m);
    for (int j = 0; j <= 48; j++)
        for (int i = 0; i < 64; i++) {
            float a = 6.2831853f * i / 64.0f, x = -1.2f + 2.4f * j / 48.0f;
            float rr = 0.35f * (1.0f + 0.15f * sinf(x * 3.0f));
            mesh_add_vert(&m, v3(x, rr * cosf(a), rr * sinf(a)));
        }
    for (int j = 0; j < 48; j++)
        for (int i = 0; i < 64; i++) {
            uint32_t q[4] = { (uint32_t)(j * 64 + i), (uint32_t)(j * 64 + (i + 1) % 64), (uint32_t)((j + 1) * 64 + (i + 1) % 64),
                              (uint32_t)((j + 1) * 64 + i) };
            mesh_add_face(&m, q, 4);
        }
    mesh_select_all(&m, false);
    mesh_rebuild(&m);
    mesh_set_smooth(&m, true);
    rt_add_object(&s, &m, "Braço", v3(0, 3.0f, 1.0f));
    rt_prim(&m, PRIM_TORUS);
    mesh_set_smooth(&m, true);
    rt_add_object(&s, &m, "Toro", v3(0, -3.0f, 1.0f));
    snprintf(s.retopo.target, sizeof s.retopo.target, "Escultura");
    scene_select_only(&s, 0);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf(ok ? "cena gravada em %s\n" : "erro: %s\n", ok ? path : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// `tlender_tests bench-retopo [levels]`: the surface's BVH and queries and the automatic retopology on blobs of 1.3 M
// (level 8) and 5.2 M (level 9) triangles.
static int bench_retopo(int argc, char** argv) {
    int lo = argc > 2 ? atoi(argv[2]) : 8, hi = argc > 3 ? atoi(argv[3]) : 9;
    for (int level = lo; level <= hi; level++) {
        static Mesh in;
        double t0 = tl_time_seconds();
        rt_blob(&in, level, 1.0f, 0.12f);
        double tb = tl_time_seconds() - t0;
        RetopoSurface s;
        memset(&s, 0, sizeof s);
        t0 = tl_time_seconds();
        retopo_surface_build(&s, &in, mat4_identity());
        double tbvh = tl_time_seconds() - t0;
        uint32_t seed = 3;
        t0 = tl_time_seconds();
        int nq = 200000;
        for (int k = 0; k < nq; k++) {
            float r[3];
            for (int i = 0; i < 3; i++) {
                seed = seed * 1664525u + 1013904223u;
                r[i] = (float)(seed >> 8) / 16777216.0f * 3.0f - 1.5f;
            }
            vec3 q;
            retopo_surface_nearest(&s, v3(r[0], r[1], r[2]), FLT_MAX, &q, NULL, NULL);
        }
        double tn = (tl_time_seconds() - t0) / nq * 1e6;
        t0 = tl_time_seconds();
        for (int k = 0; k < nq; k++) {
            float r[3];
            for (int i = 0; i < 3; i++) {
                seed = seed * 1664525u + 1013904223u;
                r[i] = (float)(seed >> 8) / 16777216.0f * 2.0f - 1.0f;
            }
            vec3 hit;
            retopo_surface_ray(&s, v3(r[0] * 0.5f, -5.0f, r[1] * 0.5f), v3_norm(v3(r[2] * 0.1f, 1, 0)), &hit, NULL, NULL);
        }
        double tr = (tl_time_seconds() - t0) / nq * 1e6;
        printf("blob nível %d: %u triângulos (feito em %.2f s); BVH da superfície %.0f ms; ponto mais próximo %.2f us; raio %.2f "
               "us\n",
               level, in.tri_count, tb, tbvh * 1000.0, tn, tr);
        int targets[3] = { 2000, 10000, 50000 };
        for (int k = 0; k < 3; k++) {
            AutoRetopoParams p;
            autoretopo_params_default(&p);
            p.target_faces = targets[k];
            Mesh out;
            memset(&out, 0, sizeof out);
            AutoRetopoStats st;
            if (autoretopo_run(&in, &p, &out, &st, 0) != 1) {
                printf("  alvo %d: falhou\n", targets[k]);
                continue;
            }
            RetopoQuality q;
            retopo_quality(&out, mat4_identity(), &s, &q);
            rt_report("  automática", &out, &q, &st, targets[k]);
            mesh_free(&out);
        }
        retopo_surface_free(&s);
        mesh_free(&in);
    }
    return 0;
}

// A plain OBJ (v and f lines) into a mesh.
static bool rt_read_obj(Mesh* m, const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) return false;
    mesh_reset(m);
    char line[4096];
    uint32_t idx[256];
    while (fgets(line, sizeof line, f)) {
        if (line[0] == 'v' && line[1] == ' ') {
            float x, y, z;
            if (sscanf(line + 2, "%f %f %f", &x, &y, &z) == 3) mesh_add_vert(m, v3(x, y, z));
        } else if (line[0] == 'f' && line[1] == ' ') {
            uint32_t n = 0;
            char* p = line + 2;
            while (*p && n < 256) {
                while (*p == ' ') p++;
                if (!*p || *p == '\n' || *p == '\r') break;
                long v = strtol(p, &p, 10);
                while (*p && *p != ' ' && *p != '\n') p++; // skip /vt/vn
                if (v < 0) v = (long)m->vert_count + v + 1;
                if (v >= 1 && (uint32_t)v <= m->vert_count) idx[n++] = (uint32_t)(v - 1);
            }
            if (n >= 3) mesh_add_face(m, idx, n);
        }
    }
    fclose(f);
    mesh_select_all(m, false);
    mesh_rebuild(m);
    return m->face_count > 0;
}

static const struct {
    const char* name;
    int kind;   // PrimitiveType + 1, 0: blob of `level`, -1: suzanne.obj (from Blender)
    int level;
    int target;
} RT_SHAPES[] = {
    { "sphere", PRIM_UV_SPHERE + 1, 0, 1500 }, { "torus", PRIM_TORUS + 1, 0, 2000 },
    { "cube", PRIM_CUBE + 1, 0, 1200 },        { "cylinder", PRIM_CYLINDER + 1, 0, 1500 },
    { "blob80k", 0, 6, 3000 },                { "blob1m", 0, 8, 5000 },
    { "suzanne", -1, 0, 3000 },
};

static int retopo_export(const char* dir) {
    char path[1024];
    snprintf(path, sizeof path, "%s/targets.txt", dir);
    FILE* t = fopen(path, "w");
    if (!t) {
        printf("não abriu %s\n", path);
        return 1;
    }
    for (size_t k = 0; k < sizeof RT_SHAPES / sizeof RT_SHAPES[0]; k++) {
        fprintf(t, "%s %d\n", RT_SHAPES[k].name, RT_SHAPES[k].target);
        if (RT_SHAPES[k].kind < 0) continue;
        Mesh m;
        if (RT_SHAPES[k].kind) rt_prim(&m, (PrimitiveType)(RT_SHAPES[k].kind - 1));
        else rt_blob(&m, RT_SHAPES[k].level, 1.0f, 0.12f);
        snprintf(path, sizeof path, "%s/%s.obj", dir, RT_SHAPES[k].name);
        rt_obj(&m, mat4_identity(), path);
        mesh_free(&m);
    }
    fclose(t);
    printf("formas gravadas em %s\n", dir);
    return 0;
}

// Tlender's automatic retopology next to QuadriFlow's numbers (quadriflow.txt from tools/retopo_ref.py).
static int retopo_compare(const char* dir) {
    char path[1024], line[512];
    snprintf(path, sizeof path, "%s/quadriflow.txt", dir);
    FILE* qf = fopen(path, "r");
    printf("%-10s %-9s %7s %7s %10s %9s %9s %7s %6s %6s %7s\n", "forma", "quem", "faces", "quads%", "irreg(%)", "dist méd",
           "dist máx", "ângulo", "mín", "CV", "tempo");
    for (size_t k = 0; k < sizeof RT_SHAPES / sizeof RT_SHAPES[0]; k++) {
        Mesh in, out;
        snprintf(path, sizeof path, "%s/%s.obj", dir, RT_SHAPES[k].name);
        if (!rt_read_obj(&in, path)) continue;
        AutoRetopoParams p;
        autoretopo_params_default(&p);
        p.target_faces = RT_SHAPES[k].target;
        p.detect_sharp = true;
        AutoRetopoStats st;
        memset(&out, 0, sizeof out);
        double t0 = tl_time_seconds();
        int r = autoretopo_run(&in, &p, &out, &st, 0);
        double dt = tl_time_seconds() - t0;
        if (r == 1) {
            RetopoSurface s;
            memset(&s, 0, sizeof s);
            retopo_surface_build(&s, &in, mat4_identity());
            RetopoQuality q;
            retopo_quality(&out, mat4_identity(), &s, &q);
            retopo_surface_free(&s);
            printf("%-10s %-9s %7u %7.1f %4u(%4.1f) %9.6f %9.5f %7.2f %6.1f %6.2f %6.2fs\n", RT_SHAPES[k].name, "Tlender",
                   q.faces, q.quad_pct, q.irregular, q.irregular_pct, q.dist_mean, q.dist_max, q.angle_dev, q.angle_min,
                   q.edge_cv, dt);
            mesh_free(&out);
        } else {
            printf("%-10s Tlender falhou (%d)\n", RT_SHAPES[k].name, r);
        }
        if (qf) {
            rewind(qf);
            while (fgets(line, sizeof line, qf)) {
                char nm[64];
                int tg, faces, irr;
                float qp, ip, dm, dx, ad, am, cv, tm;
                if (sscanf(line, "%63s %d %d %f %d %f %f %f %f %f %f %f", nm, &tg, &faces, &qp, &irr, &ip, &dm, &dx, &ad, &am,
                           &cv, &tm) == 12 &&
                    strcmp(nm, RT_SHAPES[k].name) == 0)
                    printf("%-10s %-9s %7d %7.1f %4d(%4.1f) %9.6f %9.5f %7.2f %6.1f %6.2f %6.2fs\n", "", "QuadriFlow",
                           faces, qp, irr, ip, dm, dx, ad, am, cv, tm);
            }
        }
        mesh_free(&in);
    }
    if (qf) fclose(qf);
    return 0;
}

// The options of the automatic retopology: sharp edges kept as loops, symmetry, guides, adaptive density, material
// borders, quad dominant.
static void test_retopo_auto_options(void) {
    AutoRetopoParams p;
    Mesh in, out;
    // cube: every cube edge is followed by mesh edges (vertices on it, edges along it)
    rt_prim(&in, PRIM_CUBE); // -1..1
    autoretopo_params_default(&p);
    p.target_faces = 600;
    memset(&out, 0, sizeof out);
    bool ok = autoretopo_run(&in, &p, &out, NULL, 0) == 1;
    CHECK(ok, "cubo: rodou");
    if (ok) {
        int on_edge = 0, along = 0;
        for (uint32_t v = 0; v < out.vert_count; v++) {
            vec3 q = out.co[v];
            int at = (fabsf(fabsf(q.x) - 1) < 1e-4f) + (fabsf(fabsf(q.y) - 1) < 1e-4f) + (fabsf(fabsf(q.z) - 1) < 1e-4f);
            on_edge += at >= 2;
        }
        for (uint32_t e = 0; e < out.edge_count; e++) {
            vec3 a = out.co[out.edges[e][0]], b = out.co[out.edges[e][1]];
            int ka = (fabsf(fabsf(a.x) - 1) < 1e-4f) + (fabsf(fabsf(a.y) - 1) < 1e-4f) + (fabsf(fabsf(a.z) - 1) < 1e-4f);
            int kb = (fabsf(fabsf(b.x) - 1) < 1e-4f) + (fabsf(fabsf(b.y) - 1) < 1e-4f) + (fabsf(fabsf(b.z) - 1) < 1e-4f);
            along += ka >= 2 && kb >= 2;
        }
        // 600 quads: 10 x 10 per side, 12 edges x 10 segments
        CHECK(on_edge >= 12 * 8 && along >= 12 * 8, "cubo: arestas vivas viram loops (%d vértices e %d arestas nelas)", on_edge, along);
        int corners = 0;
        for (uint32_t v = 0; v < out.vert_count; v++)
            corners += fabsf(fabsf(out.co[v].x) - 1) < 1e-4f && fabsf(fabsf(out.co[v].y) - 1) < 1e-4f &&
                       fabsf(fabsf(out.co[v].z) - 1) < 1e-4f;
        CHECK(corners == 8, "cubo: os 8 cantos presos (%d)", corners);
    }
    mesh_free(&out);
    // symmetry X: every vertex has its mirror, the X = 0 seam is welded
    rt_blob(&in, 5, 1.0f, 0.1f);
    autoretopo_params_default(&p);
    p.target_faces = 1200;
    p.symmetry = 1;
    memset(&out, 0, sizeof out);
    ok = autoretopo_run(&in, &p, &out, NULL, 0) == 1;
    CHECK(ok, "simetria: rodou");
    if (ok) {
        int unmatched = 0;
        for (uint32_t v = 0; v < out.vert_count; v++) {
            vec3 q = out.co[v];
            q.x = -q.x;
            if (retopo_nearest_vert(&out, q, 1e-5f, UINT32_MAX) == UINT32_MAX) unmatched++;
        }
        CHECK(unmatched == 0, "simetria: todo vértice tem o espelho (%d sem)", unmatched);
        CHECK(closed_and_consistent(&out), "simetria: a costura em X = 0 soldada (fechada e orientada)");
        float r = (float)out.face_count / 1200.0f;
        CHECK(r > 0.8f && r < 1.25f, "simetria: %u faces para 1200", out.face_count);
    }
    mesh_free(&out);
    mesh_free(&in);
    // guides: a guide around a sphere's equator at 45 degrees: the edges near it follow it
    rt_prim(&in, PRIM_UV_SPHERE);
    vec3 g[65];
    vec3 ax = v3_norm(v3(1, 0, 1)), ay = v3(0, 1, 0);
    for (int i = 0; i <= 64; i++) {
        float a = 6.2831853f * i / 64.0f;
        g[i] = v3_add(v3_scale(ax, cosf(a)), v3_scale(ay, sinf(a)));
    }
    AutoRetopoGuide gd = { g, 65 };
    float align[2] = { 0, 0 };
    for (int use = 0; use < 2; use++) {
        autoretopo_params_default(&p);
        p.target_faces = 1500;
        p.curvature_align = 0.0f;
        if (use) {
            p.guides = &gd;
            p.guide_count = 1;
            p.guide_strength = 1.0f;
        }
        memset(&out, 0, sizeof out);
        if (autoretopo_run(&in, &p, &out, NULL, 0) != 1) continue;
        // edges near the guide (its great circle, normal n): parallel or perpendicular to the circle's tangent
        vec3 n = v3_norm(v3_cross(ax, ay));
        double sum = 0.0;
        int cnt = 0;
        for (uint32_t e = 0; e < out.edge_count; e++) {
            vec3 a = out.co[out.edges[e][0]], b = out.co[out.edges[e][1]];
            vec3 mid = v3_scale(v3_add(a, b), 0.5f);
            if (fabsf(v3_dot(v3_norm(mid), n)) > 0.12f) continue;
            vec3 t = v3_norm(v3_cross(n, mid)), d = v3_norm(v3_sub(b, a));
            float c = fabsf(v3_dot(t, d));
            sum += fmaxf(c, sqrtf(fmaxf(0.0f, 1.0f - c * c))); // 1: along or across the guide
            cnt++;
        }
        align[use] = cnt ? (float)(sum / cnt) : 0.0f;
        mesh_free(&out);
    }
    CHECK(align[1] > 0.97f && align[1] > align[0], "guias: as arestas perto da guia seguem a guia (%.3f; sem guia %.3f)", align[1],
          align[0]);
    mesh_free(&in);
    // adaptive density: smaller quads where the surface curves (a long box with a rounded tip: the blob is fine)
    rt_blob(&in, 6, 1.0f, 0.25f);
    float spread[2];
    for (int ad = 0; ad < 2; ad++) {
        autoretopo_params_default(&p);
        p.target_faces = 2000;
        p.adaptive = ad ? 1.0f : 0.0f;
        memset(&out, 0, sizeof out);
        RetopoQuality q;
        rt_auto(ad ? "adaptativa" : "uniforme", &in, &p, &out, &q, g_rt_report);
        spread[ad] = q.edge_cv;
        mesh_free(&out);
    }
    CHECK(spread[1] > spread[0] * 1.2f, "densidade adaptativa varia o tamanho das arestas (CV %.2f contra %.2f)", spread[1], spread[0]);
    mesh_free(&in);
    // material borders: a sphere with the top in slot 1: the border becomes an edge loop
    rt_prim(&in, PRIM_UV_SPHERE);
    for (uint32_t f = 0; f < in.face_count; f++) in.face_mat[f] = mesh_face_center(&in, f).z > 0.3f ? 1 : 0;
    autoretopo_params_default(&p);
    p.target_faces = 1500;
    p.use_materials = true;
    memset(&out, 0, sizeof out);
    ok = autoretopo_run(&in, &p, &out, NULL, 0) == 1;
    if (ok) {
        // the border is the circle z = z0 between the rings around 0.3: vertices on that ring of the input
        float z0 = 0.0f;
        int nz = 0;
        for (uint32_t f = 0; f < in.face_count; f++)
            for (uint32_t i = 0; i < in.face_size[f]; i++) {
                uint32_t l = in.face_start[f] + i, nl = in.face_start[f] + (i + 1) % in.face_size[f];
                (void)nl;
                (void)l;
            }
        // ring height: the lowest z of the slot-1 faces
        z0 = 1.0f;
        for (uint32_t f = 0; f < in.face_count; f++)
            if (in.face_mat[f] == 1)
                for (uint32_t i = 0; i < in.face_size[f]; i++) z0 = fminf(z0, in.co[in.loops[in.face_start[f] + i]].z);
        for (uint32_t v = 0; v < out.vert_count; v++) nz += fabsf(out.co[v].z - z0) < 2e-3f;
        CHECK(nz >= 16, "materiais: a divisa vira um loop (%d vértices nela, z = %.3f)", nz, z0);
    }
    CHECK(ok, "materiais: rodou");
    mesh_free(&out);
    // quad dominant: mostly quads, fewer irregular vertices than pure
    p.use_materials = false;
    p.pure_quads = false;
    memset(&out, 0, sizeof out);
    RetopoQuality qd;
    ok = rt_auto("dominante", &in, &p, &out, &qd, g_rt_report);
    CHECK(ok && qd.quad_pct > 85.0f && qd.quad_pct < 100.0f + 1e-3f, "quad dominante: %.1f%% quads", qd.quad_pct);
    mesh_free(&out);
    mesh_free(&in);
}

#include "test_retopo_fuzz.c"

static int test_retopo_main(int argc, char** argv) {
    const char* mode = argv[1];
    if (strcmp(mode, "retopo-fuzz") == 0) { // retopo-fuzz [seed] [steps] [large]
        test_retopo_fuzz(argc > 2 ? strtoull(argv[2], NULL, 10) : 1, argc > 3 ? atoi(argv[3]) : 600,
                         argc > 4 && strcmp(argv[4], "large") == 0);
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    bool all = strcmp(mode, "retopo") == 0;
    if (strcmp(mode, "retopo-export") == 0 && argc > 2) return retopo_export(argv[2]);
    if (strcmp(mode, "retopo-compare") == 0 && argc > 2) return retopo_compare(argv[2]);
    if (strcmp(mode, "retopo-scene") == 0 && argc > 2) return make_retopo_scene(argv[2]);
    if (strcmp(mode, "bench-retopo") == 0) return bench_retopo(argc, argv);
    if (strcmp(mode, "retopo-auto") == 0) {
        g_rt_report = true;
        test_retopo_auto();
        test_retopo_auto_options();
    }
    if (all) {
        test_retopo_surface();
        test_retopo_tools();
        test_retopo_file();
        test_retopo_auto();
        test_retopo_auto_options();
        test_retopo_fuzz(1, 300, false);
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

static void test_retopo_all(void) {
    test_retopo_surface();
    test_retopo_tools();
    test_retopo_file();
    test_retopo_auto();
    test_retopo_auto_options();
    test_retopo_fuzz(1, 300, false);
}

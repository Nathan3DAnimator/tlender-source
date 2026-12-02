// MR-C, the cut and topology tools of the market (tlender_tests mrcorte; included by test_core.c): Multi-Cut and the
// inserted loop, Connect (edges with slide and pinch, vertices), Close Hole (n-gon, fan, grid of quads), Stitch borders,
// Target Weld and Smart Extrude (plain, boolean through a wall, fused outward). Each case checks the topology (vertex
// and face counts, faces by size, open and non-manifold edges, Euler), that UVs and material slots carry over, the
// region path the app runs (hs_exec on mesh_local, positions found again) and, on a grid of 1000 x 1000 quads, that
// each tool runs on its region in a reasonable time. Modes: mrcorte, bench-mrcorte [side].
#include "app_hs.h"
#include "mesh_local.h"
#include "mesh_ops.h"
#include "mesh_ops_util.h"
#include "mesh_topo.h"

// --- Meshes ---------------------------------------------------------------------------------------------------------

// nx x ny quads on z = 0 over [-1, 1]^2, UV = the position mapped to [0, 1]^2, slot (x + y) % 2.
static void mr_grid(Mesh* m, int nx, int ny) {
    mesh_free(m);
    mesh_reset(m);
    for (int y = 0; y <= ny; y++)
        for (int x = 0; x <= nx; x++) mesh_add_vert(m, v3((float)x / nx * 2.0f - 1.0f, (float)y / ny * 2.0f - 1.0f, 0.0f));
    for (int y = 0; y < ny; y++)
        for (int x = 0; x < nx; x++) {
            uint32_t a = (uint32_t)(y * (nx + 1) + x);
            uint32_t q[4] = { a, a + 1, a + (uint32_t)nx + 2, a + (uint32_t)nx + 1 };
            float uv[4][2];
            for (int k = 0; k < 4; k++) uv[k][0] = (m->co[q[k]].x + 1.0f) * 0.5f, uv[k][1] = (m->co[q[k]].y + 1.0f) * 0.5f;
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
            m->face_mat[m->face_count - 1] = (uint16_t)((x + y) % 2);
        }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

// A box [lo, hi] with outward faces; slot = the axis of the face's normal (0 x, 1 y, 2 z); UV = two of the coordinates.
static void mr_box(Mesh* m, vec3 lo, vec3 hi) {
    mesh_free(m);
    mesh_reset(m);
    for (int i = 0; i < 8; i++) mesh_add_vert(m, v3(i & 1 ? hi.x : lo.x, i & 2 ? hi.y : lo.y, i & 4 ? hi.z : lo.z));
    static const uint32_t F[6][4] = { { 0, 4, 6, 2 }, { 1, 3, 7, 5 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 2, 3, 1 }, { 4, 5, 7, 6 } };
    static const uint16_t AX[6] = { 0, 0, 1, 1, 2, 2 };
    for (int f = 0; f < 6; f++) {
        float uv[4][2];
        for (int k = 0; k < 4; k++) {
            vec3 p = m->co[F[f][k]];
            uv[k][0] = AX[f] == 0 ? p.y : p.x;
            uv[k][1] = AX[f] == 2 ? p.y : p.z;
        }
        mesh_add_face_uv(m, F[f], (const float(*)[2])uv, 4);
        m->face_mat[m->face_count - 1] = AX[f];
    }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void mrc_cube(Mesh* m) { mr_box(m, v3(-1, -1, -1), v3(1, 1, 1)); }

static uint32_t mr_vert_at(const Mesh* m, vec3 p) {
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (fabsf(m->co[v].x - p.x) < 1e-4f && fabsf(m->co[v].y - p.y) < 1e-4f && fabsf(m->co[v].z - p.z) < 1e-4f) return v;
    return UINT32_MAX;
}

static uint32_t mr_edge(const Mesh* m, uint32_t a, uint32_t b) {
    for (uint32_t e = 0; e < m->edge_count; e++)
        if ((m->edges[e][0] == a && m->edges[e][1] == b) || (m->edges[e][0] == b && m->edges[e][1] == a)) return e;
    return UINT32_MAX;
}
static uint32_t mr_edge_at(const Mesh* m, vec3 a, vec3 b) { return mr_edge(m, mr_vert_at(m, a), mr_vert_at(m, b)); }

typedef struct MrTopo {
    uint32_t open, nonmanifold, edges;
    int euler;
    int hist[9]; // faces of 3..10 corners (8: more)
} MrTopo;

static MrTopo mr_topo(const Mesh* m) {
    MrTopo r;
    memset(&r, 0, sizeof r);
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return r;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        uint32_t c = mt_ecount(&t, e);
        if (c == 1) r.open++;
        if (c > 2) r.nonmanifold++;
    }
    r.edges = m->edge_count;
    // Euler over the vertices used by faces
    uint8_t* used = calloc(m->vert_count + 1, 1);
    uint32_t nv = 0;
    for (uint32_t l = 0; l < m->loop_count; l++) used[m->loops[l]] = 1;
    for (uint32_t v = 0; v < m->vert_count; v++) nv += used[v];
    free(used);
    r.euler = (int)nv - (int)m->edge_count + (int)m->face_count;
    for (uint32_t f = 0; f < m->face_count; f++) r.hist[m->face_size[f] < 11 ? (m->face_size[f] < 3 ? 0 : m->face_size[f] - 3) : 8]++;
    mesh_topo_free(&t);
    return r;
}

// On a planar grid the UV is a linear function of the position: every corner keeps it after a cut.
static int mr_grid_uv_bad(const Mesh* m) {
    int bad = 0;
    for (uint32_t l = 0; l < m->loop_count; l++) {
        vec3 p = m->co[m->loops[l]];
        if (fabsf(m->uv[l][0] - (p.x + 1.0f) * 0.5f) > 1e-4f || fabsf(m->uv[l][1] - (p.y + 1.0f) * 0.5f) > 1e-4f) bad++;
    }
    return bad;
}

// A box's faces: the slot is the axis of the normal.
static int mr_box_mat_bad(const Mesh* m) {
    int bad = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 n = mesh_face_normal(m, f);
        int ax = fabsf(n.x) > fabsf(n.y) ? (fabsf(n.x) > fabsf(n.z) ? 0 : 2) : (fabsf(n.y) > fabsf(n.z) ? 1 : 2);
        if (m->face_mat[f] != ax) bad++;
    }
    return bad;
}

static uint32_t mr_selected(const Mesh* m) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) n += m->vsel[v] ? 1 : 0;
    return n;
}

static KnifePoint mr_kp_edge(const Mesh* m, vec3 a, vec3 b, float t) {
    return (KnifePoint){ mo_lerp(a, b, t), KNIFE_HIT_EDGE, mr_edge_at(m, a, b) };
}
static KnifePoint mr_kp_vert(const Mesh* m, vec3 p) { return (KnifePoint){ p, KNIFE_HIT_VERT, mr_vert_at(m, p) }; }

// --- Multi-Cut and the inserted loop ---------------------------------------------------------------------------------

static void test_mrc_multicut(void) {
    Mesh m;
    memset(&m, 0, sizeof m);
    // one quad, edge to edge
    mr_grid(&m, 1, 1);
    KnifePoint p1[2] = { mr_kp_edge(&m, v3(-1, -1, 0), v3(1, -1, 0), 0.25f), mr_kp_edge(&m, v3(-1, 1, 0), v3(1, 1, 0), 0.25f) };
    uint32_t r = mesh_multicut(&m, p1, 2, v3(0, 0, -1));
    MrTopo t = mr_topo(&m);
    CHECK(r && m.vert_count == 6 && m.face_count == 2 && t.hist[1] == 2 && t.open == 6 && t.nonmanifold == 0,
          "Multi-Cut: um quad cortado de aresta a aresta (V %u, F %u, quads %d)", m.vert_count, m.face_count, t.hist[1]);
    CHECK(mr_grid_uv_bad(&m) == 0 && mr_selected(&m) == 2, "Multi-Cut: UVs nos cantos novos e o corte selecionado");
    // vertex to vertex: Connect
    mr_grid(&m, 1, 1);
    KnifePoint p2[2] = { mr_kp_vert(&m, v3(-1, -1, 0)), mr_kp_vert(&m, v3(1, 1, 0)) };
    r = mesh_multicut(&m, p2, 2, v3(0, 0, -1));
    t = mr_topo(&m);
    CHECK(r && m.vert_count == 4 && m.face_count == 2 && t.hist[0] == 2, "Multi-Cut: clicar dois vértices liga os vértices (2 triângulos)");
    // across three faces, each pair through the face they share
    mr_grid(&m, 3, 2);
    float y = -0.5f;
    KnifePoint p3[4];
    for (int i = 0; i < 4; i++) {
        float x = (float)i / 3.0f * 2.0f - 1.0f;
        p3[i] = mr_kp_edge(&m, v3(x, -1, 0), v3(x, 0, 0), 0.5f);
        (void)y;
    }
    r = mesh_multicut(&m, p3, 4, v3(0, 0, -1));
    t = mr_topo(&m);
    CHECK(r && m.vert_count == 16 && m.face_count == 9 && t.hist[1] == 9 && mr_grid_uv_bad(&m) == 0,
          "Multi-Cut: corte por três faces (V %u, F %u)", m.vert_count, m.face_count);
    // a point inside the face between two edge points
    mr_grid(&m, 1, 1);
    KnifePoint p4[3] = { mr_kp_edge(&m, v3(-1, -1, 0), v3(1, -1, 0), 0.5f), { v3(0.3f, 0.1f, 0), KNIFE_HIT_FACE, 0 },
                         mr_kp_edge(&m, v3(-1, 1, 0), v3(1, 1, 0), 0.5f) };
    r = mesh_multicut(&m, p4, 3, v3(0, 0, -1));
    t = mr_topo(&m);
    CHECK(r && m.vert_count == 7 && m.face_count == 2 && t.hist[2] == 2 && mr_grid_uv_bad(&m) == 0,
          "Multi-Cut: ponto dentro da face (V %u, F %u, pentágonos %d)", m.vert_count, m.face_count, t.hist[2]);
    // two points with no face in common: the Knife over the surface
    mr_grid(&m, 2, 1);
    KnifePoint p5[2] = { mr_kp_edge(&m, v3(-1, -1, 0), v3(-1, 1, 0), 0.5f), mr_kp_edge(&m, v3(1, -1, 0), v3(1, 1, 0), 0.5f) };
    r = mesh_multicut(&m, p5, 2, v3(0, 0, -1));
    t = mr_topo(&m);
    CHECK(r && m.vert_count == 9 && m.face_count == 4 && t.hist[1] == 4,
          "Multi-Cut: pontos sem face em comum cortam pela superfície (V %u, F %u)", m.vert_count, m.face_count);
    // an n-gon: vertex 0 to vertex 3 of a hexagon
    mesh_free(&m);
    mesh_reset(&m);
    uint32_t hex[6];
    for (int i = 0; i < 6; i++) hex[i] = mesh_add_vert(&m, v3(cosf(i * TL_PI / 3.0f), sinf(i * TL_PI / 3.0f), 0));
    mesh_add_face(&m, hex, 6);
    mesh_rebuild(&m);
    KnifePoint p6[2] = { mr_kp_vert(&m, m.co[0]), mr_kp_vert(&m, m.co[3]) };
    r = mesh_multicut(&m, p6, 2, v3(0, 0, -1));
    t = mr_topo(&m);
    CHECK(r && m.face_count == 2 && t.hist[1] == 2, "Multi-Cut: n-gon (hexágono) em dois quads");
    mesh_free(&m);
}

static void test_mrc_insert_loop(void) {
    Mesh m;
    memset(&m, 0, sizeof m);
    mrc_cube(&m);
    uint32_t a = mr_vert_at(&m, v3(-1, -1, -1)), b = mr_vert_at(&m, v3(-1, -1, 1)), e = mr_edge(&m, a, b);
    vec3 seg[16][2];
    uint32_t ns = mesh_insert_loop_preview(&m, NULL, e, a, 0.25f, seg, 16);
    bool flat = ns == 4;
    for (uint32_t i = 0; i < ns; i++) flat = flat && fabsf(seg[i][0].z + 0.5f) < 1e-5f && fabsf(seg[i][1].z + 0.5f) < 1e-5f;
    CHECK(flat, "Inserir loop: a prévia tem 4 segmentos, paralelos (z = -0,5)");
    uint32_t r = mesh_insert_loop(&m, e, a, 0.25f);
    MrTopo t = mr_topo(&m);
    uint32_t at = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) at += fabsf(m.co[v].z + 0.5f) < 1e-5f ? 1 : 0;
    CHECK(r && m.vert_count == 12 && m.face_count == 10 && t.hist[1] == 10 && t.open == 0 && t.nonmanifold == 0 && at == 4 &&
              t.euler == 2,
          "Inserir loop no cubo: V %u, F %u, fechado, 4 vértices novos em z = -0,5", m.vert_count, m.face_count);
    CHECK(mr_box_mat_bad(&m) == 0 && mr_selected(&m) == 4, "Inserir loop: slots das faces mantidos e o loop selecionado");
    // measured from the other end
    mrc_cube(&m);
    e = mr_edge(&m, a, b);
    mesh_insert_loop(&m, e, b, 0.25f);
    at = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) at += fabsf(m.co[v].z - 0.5f) < 1e-5f ? 1 : 0;
    CHECK(at == 4, "Inserir loop: medido da outra ponta (z = 0,5)");
    // a strip: the ring runs across the three quads; region path (hs_exec, the edge found by positions)
    mr_grid(&m, 3, 1);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_INSERT_LOOP;
    c.p.iloop.a = v3(-1, -1, 0);
    c.p.iloop.b = v3(-1, 1, 0);
    c.p.iloop.t = 0.5f;
    mesh_select_all(&m, true);
    r = mesh_op_local(&m, NULL, hs_exec, &c);
    t = mr_topo(&m);
    CHECK(r && m.vert_count == 12 && m.face_count == 6 && mr_grid_uv_bad(&m) == 0, "Inserir loop pela região: faixa de 3 quads (V %u, F %u)",
          m.vert_count, m.face_count);
    mesh_free(&m);
}

// --- Connect -----------------------------------------------------------------------------------------------------------

static void test_mrc_connect(void) {
    Mesh m;
    memset(&m, 0, sizeof m);
    ConnectParams p;
    // a strip of 3 quads all selected, the left side edge active: the ring runs across the three
    mr_grid(&m, 3, 1);
    mesh_select_all(&m, true);
    connect_params_default(&p);
    p.segments = 2;
    p.mode = CONNECT_EDGES;
    p.active_edge = mr_edge_at(&m, v3(-1, -1, 0), v3(-1, 1, 0));
    uint32_t r = mesh_connect(&m, &p);
    MrTopo t = mr_topo(&m);
    uint32_t third = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) third += fabsf(fabsf(m.co[v].y) - 1.0f / 3.0f) < 1e-4f ? 1 : 0;
    CHECK(r && m.vert_count == 16 && m.face_count == 9 && t.hist[1] == 9 && third == 8 && mr_grid_uv_bad(&m) == 0,
          "Connect: anel de 3 quads, 2 segmentos (V %u, F %u, %u vértices em y = ±1/3)", m.vert_count, m.face_count, third);
    // the bottom edge active: its quad only, across
    mr_grid(&m, 3, 1);
    mesh_select_all(&m, true);
    p.active_edge = mr_edge_at(&m, v3(-1, -1, 0), v3(-1.0f / 3.0f, -1, 0));
    r = mesh_connect(&m, &p);
    CHECK(r && m.vert_count == 12 && m.face_count == 5, "Connect: a aresta ativa escolhe a direção (V %u, F %u)", m.vert_count,
          m.face_count);
    // slide and pinch
    mr_grid(&m, 1, 1);
    mesh_select_all(&m, true);
    connect_params_default(&p);
    p.mode = CONNECT_EDGES;
    p.active_edge = mr_edge_at(&m, v3(-1, -1, 0), v3(-1, 1, 0));
    p.slide = 0.5f;
    mesh_connect(&m, &p);
    float y0 = 9.0f, y1 = -9.0f;
    for (uint32_t v = 4; v < m.vert_count; v++) y0 = fminf(y0, m.co[v].y), y1 = fmaxf(y1, m.co[v].y);
    CHECK(m.vert_count == 6 && fabsf(y0 - y1) < 1e-5f && fabsf(fabsf(y0) - 0.5f) < 1e-5f, "Connect: deslizar 0,5 (paralelo, |y| = 0,5)");
    mr_grid(&m, 1, 1);
    mesh_select_all(&m, true);
    p.slide = 0.0f;
    p.pinch = 1.0f;
    p.segments = 2;
    mesh_connect(&m, &p);
    int at = 0;
    for (uint32_t v = 4; v < m.vert_count; v++) at += fabsf(fabsf(m.co[v].y) - 2.0f / 3.0f) < 1e-4f ? 1 : 0;
    CHECK(m.vert_count == 8 && at == 4, "Connect: pinça 1 abre os segmentos (y = ±2/3)");
    // vertices: the diagonal of a quad
    mr_grid(&m, 1, 1);
    m.vsel[mr_vert_at(&m, v3(-1, -1, 0))] = m.vsel[mr_vert_at(&m, v3(1, 1, 0))] = true;
    connect_params_default(&p);
    p.mode = CONNECT_VERTS;
    r = mesh_connect(&m, &p);
    t = mr_topo(&m);
    CHECK(r && m.face_count == 2 && t.hist[0] == 2, "Connect: vértices da diagonal ligados");
    // the region path with the active edge by positions
    mr_grid(&m, 3, 1);
    mesh_select_all(&m, true);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_MT_CONNECT;
    connect_params_default(&c.p.connect.cp);
    c.p.connect.cp.mode = CONNECT_EDGES;
    c.p.connect.a = v3(-1, -1, 0);
    c.p.connect.b = v3(-1, 1, 0);
    c.p.connect.has_active = true;
    r = mesh_op_local(&m, NULL, hs_exec, &c);
    CHECK(r && m.vert_count == 12 && m.face_count == 6, "Connect pela região (V %u, F %u)", m.vert_count, m.face_count);
    mesh_free(&m);
}

// --- Close Hole --------------------------------------------------------------------------------------------------------

// A 4 x 4 grid without its middle 2 x 2 quads: a hole of 8 vertices (the middle vertex is left without faces).
static void mr_grid_hole(Mesh* m) {
    mesh_free(m);
    mesh_reset(m);
    int n = 4;
    for (int y = 0; y <= n; y++)
        for (int x = 0; x <= n; x++) mesh_add_vert(m, v3((float)x / n * 2.0f - 1.0f, (float)y / n * 2.0f - 1.0f, 0.0f));
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) {
            if (x >= 1 && x <= 2 && y >= 1 && y <= 2) continue;
            uint32_t a = (uint32_t)(y * (n + 1) + x);
            uint32_t q[4] = { a, a + 1, a + (uint32_t)n + 2, a + (uint32_t)n + 1 };
            float uv[4][2];
            for (int k = 0; k < 4; k++) uv[k][0] = (m->co[q[k]].x + 1.0f) * 0.5f, uv[k][1] = (m->co[q[k]].y + 1.0f) * 0.5f;
            mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
            m->face_mat[m->face_count - 1] = 1;
        }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void test_mrc_close_hole(void) {
    Mesh m;
    memset(&m, 0, sizeof m);
    // an open box (the top face gone)
    mrc_cube(&m);
    {
        Mesh o;
        mesh_reset(&o);
        for (uint32_t v = 0; v < m.vert_count; v++) mesh_add_vert(&o, m.co[v]);
        for (uint32_t f = 0; f < m.face_count; f++) {
            if (mesh_face_normal(&m, f).z > 0.5f) continue;
            mesh_add_face_uv(&o, m.loops + m.face_start[f], (const float(*)[2])(m.uv + m.face_start[f]), m.face_size[f]);
            o.face_mat[o.face_count - 1] = m.face_mat[f];
        }
        mesh_rebuild(&o);
        mesh_free(&m);
        m = o;
    }
    uint32_t top = mr_edge_at(&m, v3(-1, -1, 1), v3(1, -1, 1));
    uint32_t loop[16];
    uint32_t n = mesh_hole_loop(&m, NULL, top, loop, 16);
    CHECK(n == 4, "Fechar furo: a borda do furo tem 4 vértices (%u)", n);
    Mesh keep;
    memset(&keep, 0, sizeof keep);
    mesh_copy(&keep, &m);
    uint32_t r = mesh_close_hole(&m, top, HOLE_NGON);
    MrTopo t = mr_topo(&m);
    uint32_t cap = UINT32_MAX;
    for (uint32_t f = 0; f < m.face_count; f++)
        if (mesh_face_center(&m, f).z > 0.99f) cap = f;
    CHECK(r == 1 && m.face_count == 6 && t.open == 0 && t.nonmanifold == 0 && cap != UINT32_MAX &&
              mesh_face_normal(&m, cap).z > 0.99f && mr_selected(&m) == 4,
          "Fechar furo (n-gon): caixa fechada, a tampa para fora e selecionada");
    mesh_free(&m);
    memset(&m, 0, sizeof m);
    mesh_copy(&m, &keep);
    r = mesh_close_hole(&m, top, HOLE_FAN);
    t = mr_topo(&m);
    CHECK(r == 4 && m.vert_count == 9 && m.face_count == 9 && t.open == 0 && t.hist[0] == 4 && t.euler == 2,
          "Fechar furo (leque): 4 triângulos em volta do vértice do meio, fechado");
    mesh_free(&m);
    mesh_free(&keep);
    // a hole of 8 vertices inside a grid: n-gon, fan, grid of quads; UVs and slots from the faces around
    memset(&m, 0, sizeof m);
    mr_grid_hole(&m);
    uint32_t he = mr_edge_at(&m, v3(-0.5f, -0.5f, 0), v3(0, -0.5f, 0));
    r = mesh_close_hole(&m, he, HOLE_NGON);
    t = mr_topo(&m);
    CHECK(r == 1 && m.face_count == 13 && t.open == 16 && t.hist[5] == 1 && mr_grid_uv_bad(&m) == 0,
          "Fechar furo de 8 vértices (n-gon): 13 faces, só a borda de fora aberta, UVs do entorno");
    bool slot_ok = true;
    for (uint32_t f = 0; f < m.face_count; f++) slot_ok = slot_ok && m.face_mat[f] == 1;
    CHECK(slot_ok, "Fechar furo: a tampa leva o slot de material das faces em volta");
    mr_grid_hole(&m);
    r = mesh_close_hole(&m, he, HOLE_FAN);
    t = mr_topo(&m);
    CHECK(r == 8 && m.face_count == 20 && t.open == 16 && mr_grid_uv_bad(&m) == 0, "Fechar furo (leque): 8 triângulos, UV do meio");
    mr_grid_hole(&m);
    r = mesh_close_hole(&m, he, HOLE_GRID);
    t = mr_topo(&m);
    CHECK(r && m.face_count == 16 && t.open == 16 && t.hist[1] == 16, "Fechar furo (grade de quads): 4 quads no furo de 8 (F %u)",
          m.face_count);
    // not a border edge, and a grid on an odd hole: nothing
    mr_grid_hole(&m);
    uint32_t inner = mr_edge_at(&m, v3(-1, -0.5f, 0), v3(-0.5f, -0.5f, 0));
    CHECK(mesh_close_hole(&m, inner, HOLE_NGON) == 0 && m.face_count == 12, "Fechar furo: aresta que não é de borda não faz nada");
    mesh_free(&m);
    mesh_reset(&m);
    for (int i = 0; i < 5; i++) mesh_add_vert(&m, v3(cosf(i * 1.2566f), sinf(i * 1.2566f), 0));
    uint32_t pent[5] = { 0, 1, 2, 3, 4 };
    mesh_add_face(&m, pent, 5);
    mesh_rebuild(&m);
    CHECK(mesh_close_hole(&m, 0, HOLE_GRID) == 0 && m.face_count == 1, "Fechar furo: grade num furo ímpar não faz nada");
    // the region path (the border selected, as the app does)
    mr_grid_hole(&m);
    for (uint32_t i = 0; i < 25; i++) m.vsel[i] = false;
    uint32_t hl[16];
    n = mesh_hole_loop(&m, NULL, he, hl, 16);
    for (uint32_t i = 0; i < n; i++) m.vsel[hl[i]] = true;
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_CLOSE_HOLE;
    c.p.hole.a = m.co[m.edges[he][0]];
    c.p.hole.b = m.co[m.edges[he][1]];
    c.p.hole.fill = HOLE_NGON;
    r = mesh_op_local(&m, NULL, hs_exec, &c);
    t = mr_topo(&m);
    CHECK(r && m.face_count == 13 && t.open == 16, "Fechar furo pela região (F %u)", m.face_count);
    mesh_free(&m);
}

// --- Stitch and Target Weld ------------------------------------------------------------------------------------------------

// Two quads side by side with a gap: [-1, 0] and [gap, gap + 1] in x, [0, 1] in y.
static void mr_two_quads(Mesh* m, float gap) {
    mesh_free(m);
    mesh_reset(m);
    float x0[2] = { -1.0f, gap };
    for (int k = 0; k < 2; k++) {
        uint32_t a = mesh_add_vert(m, v3(x0[k], 0, 0)), b = mesh_add_vert(m, v3(x0[k] + 1, 0, 0));
        uint32_t c = mesh_add_vert(m, v3(x0[k] + 1, 1, 0)), d = mesh_add_vert(m, v3(x0[k], 1, 0));
        uint32_t q[4] = { a, b, c, d };
        float uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
        mesh_add_face_uv(m, q, (const float(*)[2])uv, 4);
        m->face_mat[m->face_count - 1] = (uint16_t)k;
    }
    mesh_rebuild(m);
    mesh_select_all(m, false);
}

static void test_mrc_stitch_weld(void) {
    Mesh m;
    memset(&m, 0, sizeof m);
    mr_two_quads(&m, 0.5f);
    uint32_t ea = mr_edge_at(&m, v3(0, 0, 0), v3(0, 1, 0)), eb = mr_edge_at(&m, v3(0.5f, 0, 0), v3(0.5f, 1, 0));
    uint32_t pa[8], pb[8];
    uint32_t np = mesh_stitch_pairs(&m, NULL, ea, eb, pa, pb, 8);
    CHECK(np == 2, "Costurar: 2 pares entre as bordas que se olham (%u)", np);
    uint32_t r = mesh_stitch(&m, ea, eb, STITCH_TARGET);
    MrTopo t = mr_topo(&m);
    CHECK(r == 2 && m.vert_count == 6 && m.face_count == 2 && t.open == 6 && t.nonmanifold == 0 &&
              mr_vert_at(&m, v3(0.5f, 0, 0)) != UINT32_MAX && mr_vert_at(&m, v3(0, 0, 0)) == UINT32_MAX,
          "Costurar no destino: 6 vértices, a borda de A foi até B");
    CHECK(m.face_mat[0] == 0 && m.face_mat[1] == 1, "Costurar: slots das faces mantidos");
    mr_two_quads(&m, 0.5f);
    r = mesh_stitch(&m, ea, eb, STITCH_MIDDLE);
    CHECK(r == 2 && mr_vert_at(&m, v3(0.25f, 0, 0)) != UINT32_MAX && mr_vert_at(&m, v3(0.25f, 1, 0)) != UINT32_MAX,
          "Costurar no meio (x = 0,25)");
    // two strips of three quads, one above the other with a gap: the whole border pairs up
    mesh_free(&m);
    mesh_reset(&m);
    for (int k = 0; k < 2; k++) {
        float y0 = k ? 1.2f : 0.0f;
        uint32_t base = m.vert_count;
        for (int j = 0; j < 2; j++)
            for (int i = 0; i < 4; i++) mesh_add_vert(&m, v3((float)i, y0 + (float)j, 0));
        for (int i = 0; i < 3; i++) {
            uint32_t q[4] = { base + (uint32_t)i, base + (uint32_t)i + 1, base + 4 + (uint32_t)i + 1, base + 4 + (uint32_t)i };
            mesh_add_face(&m, q, 4);
        }
    }
    mesh_rebuild(&m);
    ea = mr_edge_at(&m, v3(1, 1, 0), v3(2, 1, 0));
    eb = mr_edge_at(&m, v3(1, 1.2f, 0), v3(2, 1.2f, 0));
    r = mesh_stitch(&m, ea, eb, STITCH_TARGET);
    t = mr_topo(&m);
    CHECK(r == 4 && m.vert_count == 12 && m.face_count == 6 && t.open == 10 && t.nonmanifold == 0 && t.euler == 1,
          "Costurar faixas: os 4 pares da borda inteira (V %u, abertas %u)", m.vert_count, t.open);
    // a square tube cut open along a side: the two sides of the slit (one border) weld, the rings stay open
    mesh_free(&m);
    mesh_reset(&m);
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 5; i++) {
            int k = i % 4;
            mesh_add_vert(&m, v3(k == 1 || k == 2 ? 1.0f : -1.0f, k >= 2 ? 1.0f : -1.0f, (float)j));
        }
    for (int i = 0; i < 4; i++) {
        uint32_t q[4] = { (uint32_t)i, (uint32_t)i + 1, (uint32_t)i + 6, (uint32_t)i + 5 };
        mesh_add_face(&m, q, 4);
    }
    mesh_rebuild(&m);
    ea = mr_edge(&m, 0, 5);
    eb = mr_edge(&m, 4, 9);
    np = mesh_stitch_pairs(&m, NULL, ea, eb, pa, pb, 8);
    r = mesh_stitch(&m, ea, eb, STITCH_TARGET);
    t = mr_topo(&m);
    CHECK(np == 2 && r == 2 && m.vert_count == 8 && t.open == 8 && t.nonmanifold == 0,
          "Costurar a fenda de um tubo: 2 pares, os anéis de cima e de baixo continuam abertos (pares %u, V %u)", np, m.vert_count);
    // Target Weld: vertex onto vertex, in the middle, edge onto edge
    mr_grid(&m, 1, 1);
    r = mesh_target_weld(&m, TWELD_VERT, mr_vert_at(&m, v3(1, -1, 0)), mr_vert_at(&m, v3(-1, -1, 0)), false);
    t = mr_topo(&m);
    CHECK(r == 1 && m.vert_count == 3 && m.face_count == 1 && t.hist[0] == 1, "Solda no alvo: vértice no vizinho, o quad vira triângulo");
    mr_grid(&m, 1, 1);
    r = mesh_target_weld(&m, TWELD_VERT, mr_vert_at(&m, v3(1, -1, 0)), mr_vert_at(&m, v3(-1, -1, 0)), true);
    CHECK(r == 1 && mr_vert_at(&m, v3(0, -1, 0)) != UINT32_MAX, "Solda no alvo no meio (x = 0)");
    mr_two_quads(&m, 0.5f);
    ea = mr_edge_at(&m, v3(0, 0, 0), v3(0, 1, 0));
    eb = mr_edge_at(&m, v3(0.5f, 0, 0), v3(0.5f, 1, 0));
    r = mesh_target_weld(&m, TWELD_EDGE, ea, eb, false);
    t = mr_topo(&m);
    CHECK(r == 2 && m.vert_count == 6 && m.face_count == 2 && t.open == 6, "Solda no alvo: aresta sobre aresta (as pontas pareadas)");
    // the region path of the stitch (the pairs selected, as the app does)
    mr_two_quads(&m, 0.5f);
    mesh_select_all(&m, true);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_STITCH;
    c.p.stitch.a0 = v3(0, 0, 0);
    c.p.stitch.a1 = v3(0, 1, 0);
    c.p.stitch.b0 = v3(0.5f, 0, 0);
    c.p.stitch.b1 = v3(0.5f, 1, 0);
    c.p.stitch.mode = STITCH_TARGET;
    r = mesh_op_local(&m, NULL, hs_exec, &c);
    CHECK(r && m.vert_count == 6 && m.face_count == 2, "Costurar pela região (V %u)", m.vert_count);
    mesh_free(&m);
}

// --- Smart Extrude -------------------------------------------------------------------------------------------------------

// A cube with a 3 x 3 top: loops at x, y = -1/3 and 1/3 (the middle top face is [-1/3, 1/3]^2); that face selected.
static void mr_cube_33(Mesh* m) {
    mrc_cube(m);
    for (int axis = 0; axis < 2; axis++) {
        vec3 a = axis ? v3(-1, -1, -1) : v3(-1, -1, -1), b = axis ? v3(-1, 1, -1) : v3(1, -1, -1);
        uint32_t va = mr_vert_at(m, a);
        mesh_insert_loop(m, mr_edge(m, va, mr_vert_at(m, b)), va, 1.0f / 3.0f);
        vec3 a2 = axis ? v3(-1, -1.0f / 3.0f, -1) : v3(-1.0f / 3.0f, -1, -1);
        va = mr_vert_at(m, a2);
        mesh_insert_loop(m, mr_edge(m, va, mr_vert_at(m, b)), va, 0.5f);
    }
    mesh_select_all(m, false);
    for (uint32_t v = 0; v < m->vert_count; v++)
        m->vsel[v] = fabsf(m->co[v].z - 1.0f) < 1e-5f && fabsf(m->co[v].x) < 0.34f && fabsf(m->co[v].y) < 0.34f;
}

static bool mr_one_piece(const Mesh* m) {
    uint32_t* par = malloc(sizeof *par * (m->vert_count + 1));
    for (uint32_t v = 0; v < m->vert_count; v++) par[v] = v;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t i = 1; i < m->face_size[f]; i++) {
            uint32_t a = m->loops[m->face_start[f]], b = m->loops[m->face_start[f] + i];
            while (par[a] != a) a = par[a];
            while (par[b] != b) b = par[b];
            par[b] = a;
        }
    uint32_t roots = 0;
    uint8_t* used = calloc(m->vert_count + 1, 1);
    for (uint32_t l = 0; l < m->loop_count; l++) used[m->loops[l]] = 1;
    for (uint32_t v = 0; v < m->vert_count; v++) roots += used[v] && par[v] == v ? 1 : 0;
    free(par), free(used);
    return roots == 1;
}

static void test_mrc_smart_extrude(void) {
    Mesh m;
    memset(&m, 0, sizeof m);
    SmartExtrudeParams p = { 1.0f, v3(0, 0, 0), true };
    // outward, nothing crossed: the plain extrusion
    mrc_cube(&m);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = m.co[v].z > 0.5f;
    CHECK(!mesh_smart_extrude_hits(&m, &p), "Smart Extrude: para fora no vazio não atravessa nada");
    uint32_t r = mesh_smart_extrude(&m, &p);
    MrTopo t = mr_topo(&m);
    uint32_t capsel = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) capsel += m.vsel[v] && fabsf(m.co[v].z - 2.0f) < 1e-5f ? 1 : 0;
    CHECK(r && m.vert_count == 12 && m.face_count == 10 && t.open == 0 && t.nonmanifold == 0 && capsel == 4 && mr_selected(&m) == 4,
          "Smart Extrude para fora: extrusão comum (V %u, F %u), a tampa em z = 2 selecionada", m.vert_count, m.face_count);
    CHECK(mr_box_mat_bad(&m) == 0, "Smart Extrude: slots das faces mantidos");
    // inward, short: the plain extrusion too
    mrc_cube(&m);
    for (uint32_t v = 0; v < m.vert_count; v++) m.vsel[v] = m.co[v].z > 0.5f;
    p.distance = -0.5f;
    r = mesh_smart_extrude(&m, &p);
    t = mr_topo(&m);
    CHECK(r && m.vert_count == 12 && m.face_count == 10 && t.open == 0 && t.euler == 2, "Smart Extrude para dentro, curto: extrusão comum");
    // inward through the bottom: a hole (the boolean)
    mr_cube_33(&m);
    CHECK(mesh_selected_face_count(&m) == 1, "Smart Extrude: o quadrado do meio do topo selecionado (%u faces)", mesh_selected_face_count(&m));
    p.distance = -3.0f;
    CHECK(mesh_smart_extrude_hits(&m, &p), "Smart Extrude para dentro além do fundo atravessa a parede");
    r = mesh_smart_extrude(&m, &p);
    t = mr_topo(&m);
    uint32_t hitf = UINT32_MAX;
    float hit = mesh_ray_hit(&m, v3(0, 0, 5), v3(0, 0, -1), &hitf);
    CHECK(r && t.open == 0 && t.nonmanifold == 0 && t.euler == 0 && hit < 0.0f,
          "Smart Extrude através: um furo (fechado, Euler %d = toro, o raio pelo meio passa)", t.euler);
    // outward into another box: fused into one closed piece
    {
        Mesh a, b;
        memset(&a, 0, sizeof a);
        memset(&b, 0, sizeof b);
        mrc_cube(&a);
        mr_box(&b, v3(2, -1.5f, -1.5f), v3(4, 1.5f, 1.5f));
        mesh_append(&a, &b, mat4_identity(), 0);
        mesh_rebuild(&a);
        mesh_free(&b);
        mesh_free(&m);
        m = a;
    }
    mesh_select_all(&m, false);
    for (uint32_t v = 0; v < 8; v++) m.vsel[v] = m.co[v].x > 0.5f;
    p.distance = 2.5f;
    CHECK(mesh_smart_extrude_hits(&m, &p), "Smart Extrude para fora encosta na outra caixa");
    r = mesh_smart_extrude(&m, &p);
    t = mr_topo(&m);
    CHECK(r && t.open == 0 && t.nonmanifold == 0 && t.euler == 2 && mr_one_piece(&m),
          "Smart Extrude para fora: fundido com a outra caixa (uma peça fechada, Euler %d)", t.euler);
    // the plain one with fuse off goes through
    mr_cube_33(&m);
    p.distance = -3.0f;
    p.fuse = false;
    mesh_smart_extrude(&m, &p);
    hit = mesh_ray_hit(&m, v3(0, 0, 5), v3(0, 0, -1), &hitf);
    CHECK(hit >= 0.0f, "Smart Extrude sem booleano: a extrusão comum (sem furo)");
    // the region path (the app's): wide region on the whole piece
    mr_cube_33(&m);
    HsCall c;
    memset(&c, 0, sizeof c);
    c.op = HSOP_SMART_EXTRUDE;
    c.p.smart.sx.distance = -3.0f;
    c.p.smart.sx.fuse = true;
    c.p.smart.wide = true;
    uint8_t* all = malloc(m.face_count + 1);
    memset(all, 1, m.face_count);
    r = mesh_op_local(&m, all, hs_exec, &c);
    free(all);
    t = mr_topo(&m);
    CHECK(r && t.open == 0 && t.euler == 0, "Smart Extrude pela região (a peça inteira): o furo");
    mesh_free(&m);
}

// --- A grid of side x side quads: each tool on its region ---------------------------------------------------------------

typedef struct MrRes {
    const char* name;
    double ms;
    bool ok;
} MrRes;

static void mrc_big(int side, bool verbose) {
    Mesh m;
    memset(&m, 0, sizeof m);
    double t0 = tl_time_seconds();
    mr_grid(&m, side, side);
    double tb = tl_time_seconds() - t0;
    float h = 2.0f / side;
    MrRes res[6];
    int nr = 0;
    // Multi-Cut across two faces in the middle
    {
        float x = 0.0f, y = 0.0f;
        KnifePoint p[3] = { mr_kp_edge(&m, v3(x, y, 0), v3(x, y + h, 0), 0.5f), mr_kp_edge(&m, v3(x + h, y, 0), v3(x + h, y + h, 0), 0.5f),
                            mr_kp_edge(&m, v3(x + 2 * h, y, 0), v3(x + 2 * h, y + h, 0), 0.5f) };
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_MULTICUT;
        c.p.multicut.pts = p;
        c.p.multicut.count = 3;
        c.p.multicut.view = v3(0, 0, -1);
        uint32_t F = m.face_count;
        mesh_select_all(&m, false);
        for (int i = 0; i < 3; i++) m.vsel[m.edges[p[i].index][0]] = true; // the region: faces at the points
        double s = tl_time_seconds();
        uint32_t r = mesh_op_local(&m, NULL, hs_exec, &c);
        res[nr++] = (MrRes){ "Multi-Cut", (tl_time_seconds() - s) * 1000.0, r && m.face_count == F + 2 };
    }
    // a loop across the whole grid (a ring of `side` quads)
    {
        vec3 a = v3(-1, -1, 0), b = v3(-1, -1 + h, 0);
        uint32_t e = mr_edge_at(&m, a, b);
        uint8_t* ring = calloc(m.edge_count + 1, 1);
        uint8_t* fm = calloc(m.face_count + 1, 1);
        MeshTopo tp;
        mesh_topo_build(&tp, &m);
        mesh_loopcut_ring(&m, e, ring);
        for (uint32_t i = 0; i < m.edge_count; i++)
            if (ring[i] || i == e)
                for (uint32_t q = 0; q < mt_ecount(&tp, i); q++) fm[tp.lf[mt_eloop(&tp, i, q)]] = 1;
        mesh_topo_free(&tp);
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_INSERT_LOOP;
        c.p.iloop.a = a;
        c.p.iloop.b = b;
        c.p.iloop.t = 0.5f;
        uint32_t F = m.face_count;
        mesh_select_all(&m, false);
        double s = tl_time_seconds();
        uint32_t r = mesh_op_local(&m, fm, hs_exec, &c);
        res[nr++] = (MrRes){ "Inserir loop", (tl_time_seconds() - s) * 1000.0, r && m.face_count == F + (uint32_t)side };
        free(ring), free(fm);
    }
    // Connect: one quad, its left edge active
    {
        vec3 a = v3(0.5f, 0.5f, 0), b = v3(0.5f, 0.5f + h, 0);
        mesh_select_all(&m, false);
        uint32_t va = mr_vert_at(&m, a), vb = mr_vert_at(&m, b), vc = mr_vert_at(&m, v3(0.5f + h, 0.5f, 0)),
                 vd = mr_vert_at(&m, v3(0.5f + h, 0.5f + h, 0));
        if (va != UINT32_MAX && vb != UINT32_MAX && vc != UINT32_MAX && vd != UINT32_MAX) m.vsel[va] = m.vsel[vb] = m.vsel[vc] = m.vsel[vd] = true;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_MT_CONNECT;
        connect_params_default(&c.p.connect.cp);
        c.p.connect.cp.mode = CONNECT_EDGES;
        c.p.connect.cp.segments = 3;
        c.p.connect.a = a;
        c.p.connect.b = b;
        c.p.connect.has_active = true;
        uint32_t F = m.face_count;
        double s = tl_time_seconds();
        uint32_t r = mesh_op_local(&m, NULL, hs_exec, &c);
        res[nr++] = (MrRes){ "Connect", (tl_time_seconds() - s) * 1000.0, r && m.face_count >= F + 3 };
    }
    // Smart Extrude of one face outward (nothing crossed: the plain extrusion on the region)
    {
        mesh_select_all(&m, false);
        vec3 c0 = v3(-0.5f, -0.5f, 0);
        uint32_t q[4] = { mr_vert_at(&m, c0), mr_vert_at(&m, v3(c0.x + h, c0.y, 0)), mr_vert_at(&m, v3(c0.x, c0.y + h, 0)),
                          mr_vert_at(&m, v3(c0.x + h, c0.y + h, 0)) };
        for (int i = 0; i < 4; i++)
            if (q[i] != UINT32_MAX) m.vsel[q[i]] = true;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_SMART_EXTRUDE;
        c.p.smart.sx.distance = 0.1f;
        c.p.smart.sx.fuse = true;
        uint32_t F = m.face_count;
        double s = tl_time_seconds();
        uint32_t r = mesh_op_local(&m, NULL, hs_exec, &c);
        res[nr++] = (MrRes){ "Smart Extrude", (tl_time_seconds() - s) * 1000.0, r && m.face_count == F + 4 };
    }
    // Close Hole: a face taken out, then closed by its border
    {
        Mesh o;
        mesh_reset(&o);
        uint32_t drop = m.face_count / 2 + (uint32_t)side / 2;
        vec3 pa = m.co[m.loops[m.face_start[drop]]], pb = m.co[m.loops[m.face_start[drop] + 1]];
        for (uint32_t v = 0; v < m.vert_count; v++) mesh_add_vert(&o, m.co[v]);
        for (uint32_t f = 0; f < m.face_count; f++)
            if (f != drop) mesh_add_face_uv(&o, m.loops + m.face_start[f], (const float(*)[2])(m.uv + m.face_start[f]), m.face_size[f]);
        mesh_rebuild(&o);
        mesh_free(&m);
        m = o;
        mesh_select_all(&m, false);
        uint32_t he = mr_edge_at(&m, pa, pb), hl[8];
        uint32_t n = mesh_hole_loop(&m, NULL, he, hl, 8);
        for (uint32_t i = 0; i < n; i++) m.vsel[hl[i]] = true;
        HsCall c;
        memset(&c, 0, sizeof c);
        c.op = HSOP_CLOSE_HOLE;
        c.p.hole.a = pa;
        c.p.hole.b = pb;
        c.p.hole.fill = HOLE_NGON;
        uint32_t F = m.face_count;
        double s = tl_time_seconds();
        uint32_t r = mesh_op_local(&m, NULL, hs_exec, &c);
        res[nr++] = (MrRes){ "Fechar furo", (tl_time_seconds() - s) * 1000.0, n == 4 && r && m.face_count == F + 1 };
    }
    double limit = side >= 1000 ? 3000.0 : 1000.0; // a region's operator plus the splice and rebuild of the whole mesh
    for (int i = 0; i < nr; i++) {
        if (verbose) printf("  %s: %.0f ms\n", res[i].name, res[i].ms);
        CHECK(res[i].ok && res[i].ms < limit, "Grade %dx%d (%u faces): %s na região em %.0f ms (limite %.0f)", side, side,
              (unsigned)(side * side), res[i].name, res[i].ms, limit);
    }
    if (verbose) printf("  (grade montada em %.0f ms)\n", tb * 1000.0);
    mesh_free(&m);
}

static void test_mrcorte_all(void) {
    test_mrc_multicut();
    test_mrc_insert_loop();
    test_mrc_connect();
    test_mrc_close_hole();
    test_mrc_stitch_weld();
    test_mrc_smart_extrude();
    // the toolbar: the six tools are there, with a tip
    int tools = 0;
    for (int tl = MTOOL_MULTICUT; tl <= MTOOL_TARGET_WELD; tl++) {
        const MeshToolInfo* ti = mesh_tool_info(tl);
        tools += ti && ti->label && ti->tip && strlen(ti->tip) > 40 && edit_toolbar_find_tool(tl) >= 0 ? 1 : 0;
    }
    CHECK(tools == 6, "Barra: as 6 ferramentas de corte e topologia com dica (%d)", tools);
    mrc_big(1000, false);
}

static int test_mrcorte_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-mrcorte") == 0) {
        mrc_big(argc > 2 ? atoi(argv[2]) : 1000, true);
    } else {
        test_mrcorte_all();
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

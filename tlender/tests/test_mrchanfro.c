// Chamfers and deformation of the modeling review (MR-D; tlender_tests mrchanfro; included by test_core.c): Quad
// Chamfer (only quads, counts, manifold, UVs / slots / shading kept; the modifier), Unbevel back to the cube within a
// tolerance (strips with corners, a single edge, a ring, without the bevel's face marks), the bevel's measure, chamfer
// <-> fillet and a new width (Rebevel), the falloffs of the Edit Mode transform (radial and linear weights, Twist and
// Taper) and the click action center.
#include "mesh_ops.h"
#include "mod_ops.h"
#include "mesh_topo.h"
#include "xform.h"

// Blender's default cube (2 m, at the origin) with a UV square on every face, all faces smooth, the top one slot 1.
static void mr_cube(Mesh* m) {
    mesh_reset(m);
    for (int i = 0; i < 8; i++) mesh_add_vert(m, v3(i & 1 ? 1.0f : -1.0f, i & 2 ? 1.0f : -1.0f, i & 4 ? 1.0f : -1.0f));
    static const uint32_t F[6][4] = { { 0, 2, 3, 1 }, { 4, 5, 7, 6 }, { 0, 1, 5, 4 }, { 2, 6, 7, 3 }, { 0, 4, 6, 2 }, { 1, 3, 7, 5 } };
    static const float UV[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
    for (int f = 0; f < 6; f++) mesh_add_face_uv(m, F[f], UV, 4);
    mesh_rebuild(m);
    for (uint32_t f = 0; f < m->face_count; f++) m->fflag[f] = MESH_FACE_SMOOTH;
    m->face_mat[1] = 1; // the top (z = 1)
    mesh_select_all(m, false);
}

static void mr_select(Mesh* m, const int* v, int n) {
    mesh_select_all(m, false);
    for (int i = 0; i < n; i++) m->vsel[v[i]] = true;
}

static BevelParams mr_bevel_params(float off, int seg, bool quad) {
    BevelParams p;
    bevel_params_default(&p);
    p.offset = off;
    p.segments = seg;
    p.quad = quad;
    return p;
}

static int mr_non_quads(const Mesh* m, uint32_t from) {
    int n = 0;
    for (uint32_t f = from; f < m->face_count; f++) n += m->face_size[f] != 4;
    return n;
}
static int mr_non_manifold(const Mesh* m) {
    MeshTopo t;
    if (!mesh_topo_build(&t, m)) return -1;
    int n = 0;
    for (uint32_t e = 0; e < m->edge_count; e++) n += mt_ecount(&t, e) != 2;
    mesh_topo_free(&t);
    return n;
}
static int mr_bevel_faces(const Mesh* m) {
    int n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) n += (m->fflag[f] & MESH_FACE_BEVEL) != 0;
    return n;
}
// Every vertex is a corner of the default cube (within tol).
static bool mr_is_cube(const Mesh* m, float tol) {
    if (m->vert_count != 8 || m->face_count != 6) return false;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        vec3 c = m->co[v];
        if (fabsf(fabsf(c.x) - 1.0f) > tol || fabsf(fabsf(c.y) - 1.0f) > tol || fabsf(fabsf(c.z) - 1.0f) > tol) return false;
    }
    return mr_non_quads(m, 0) == 0;
}

static void test_mr_quad_chamfer(void) {
    printf("Quad Chamfer\n");
    static const int all[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    // all the cube's edges: 1 segment (3 quads per corner), 2 (already quads), 3 (the middle loop and the grids)
    static const struct { int seg; int nf; } C[] = { { 1, 54 }, { 2, 54 }, { 3, 150 }, { 5, 6 + 12 * 6 + 8 * 27 } };
    for (int k = 0; k < (int)(sizeof C / sizeof C[0]); k++) {
        Mesh m = { 0 };
        mr_cube(&m);
        mr_select(&m, all, 8);
        BevelParams p = mr_bevel_params(0.2f, C[k].seg, true);
        uint32_t made = mesh_bevel(&m, &p);
        CHECK(made > 0, "quad chamfer %d segmentos: fez faces", C[k].seg);
        CHECK(mr_non_quads(&m, 0) == 0, "quad chamfer %d segmentos: só quads (%d não-quads)", C[k].seg, mr_non_quads(&m, 0));
        CHECK(mr_non_manifold(&m) == 0, "quad chamfer %d segmentos: manifold (%d arestas)", C[k].seg, mr_non_manifold(&m));
        CHECK((int)m.vert_count - (int)m.edge_count + (int)m.face_count == 2, "quad chamfer %d segmentos: Euler V-E+F = 2", C[k].seg);
        if (C[k].seg != 5) CHECK((int)m.face_count == C[k].nf, "quad chamfer %d segmentos: %u faces (esperado %d)", C[k].seg, m.face_count, C[k].nf);
        // attributes: the UVs inside the faces' squares, smooth everywhere, the top's slot on some faces
        bool uv_ok = true, smooth = true;
        int slot1 = 0;
        for (uint32_t l = 0; l < m.loop_count; l++)
            for (int c = 0; c < 2; c++) uv_ok &= isfinite(m.uv[l][c]) && m.uv[l][c] > -1e-4f && m.uv[l][c] < 1.0001f;
        for (uint32_t f = 0; f < m.face_count; f++) {
            smooth &= mesh_face_smooth(&m, f);
            slot1 += m.face_mat[f] == 1;
        }
        CHECK(uv_ok, "quad chamfer %d segmentos: UVs dentro do quadrado de cada face", C[k].seg);
        CHECK(smooth, "quad chamfer %d segmentos: sombreamento suave mantido", C[k].seg);
        CHECK(slot1 >= 1, "quad chamfer %d segmentos: slot de material do topo mantido", C[k].seg);
        // every vertex inside the cube, none at a corner any more
        bool inside = true;
        for (uint32_t v = 0; v < m.vert_count; v++) {
            vec3 c = m.co[v];
            inside &= fabsf(c.x) <= 1.0001f && fabsf(c.y) <= 1.0001f && fabsf(c.z) <= 1.0001f;
            inside &= !(fabsf(c.x) > 0.999f && fabsf(c.y) > 0.999f && fabsf(c.z) > 0.999f);
        }
        CHECK(inside, "quad chamfer %d segmentos: vértices dentro do cubo, cantos chanfrados", C[k].seg);
        mesh_free(&m);
    }
    // without Quad: Blender's (triangles at the corners with 1 and 3 segments)
    {
        Mesh m = { 0 };
        mr_cube(&m);
        mr_select(&m, all, 8);
        BevelParams p = mr_bevel_params(0.2f, 1, false);
        mesh_bevel(&m, &p);
        CHECK(m.face_count == 26 && mr_non_quads(&m, 0) == 8, "bevel normal: 26 faces com 8 triângulos (%u)", m.face_count);
        mesh_free(&m);
    }
    // one edge, 1 segment: the strip of 2 quads, the end faces gain a vertex
    {
        Mesh m = { 0 };
        mr_cube(&m);
        static const int e[2] = { 0, 1 };
        mr_select(&m, e, 2);
        BevelParams p = mr_bevel_params(0.2f, 1, true);
        mesh_bevel(&m, &p);
        int strip = 0, strip_quads = 0;
        for (uint32_t f = 0; f < m.face_count; f++)
            if (m.fflag[f] & MESH_FACE_BEVEL) strip++, strip_quads += m.face_size[f] == 4;
        CHECK(strip == 2 && strip_quads == 2, "quad chamfer de uma aresta: 2 quads no chanfro (%d)", strip);
        CHECK(mr_non_manifold(&m) == 0, "quad chamfer de uma aresta: manifold");
        mesh_free(&m);
    }
    // Curvature 0 (flat): the 3 segments of an edge lie on the chord
    {
        Mesh m = { 0 };
        mr_cube(&m);
        static const int e[2] = { 0, 1 };
        mr_select(&m, e, 2);
        BevelParams p = mr_bevel_params(0.2f, 3, true);
        p.flat = 1.0f;
        mesh_bevel(&m, &p);
        // the edge 0-1 runs along x at y = z = -1: every vertex of the bevel lies on the plane y + z = -1.8
        float worst = 0.0f;
        for (uint32_t v = 0; v < m.vert_count; v++) {
            vec3 c = m.co[v];
            if (c.y < -0.79f && c.z < -0.79f) worst = fmaxf(worst, fabsf(c.y + c.z + 1.8f));
        }
        CHECK(worst < 1e-4f, "curvatura 0: os segmentos ficam na corda (%g)", worst);
        mesh_free(&m);
    }
    // the modifier: Quad Chamfer through mod_bevel
    {
        Mesh in = { 0 }, out = { 0 };
        mr_cube(&in);
        BevelSettings bs;
        memset(&bs, 0, sizeof bs);
        bs.width = 0.2f;
        bs.segments = 3;
        bs.limit = BEVEL_LIMIT_ANGLE;
        bs.angle = 30.0f * TL_PI / 180.0f;
        bs.profile = 0.5f;
        bs.loop_slide = true;
        bs.material = -1;
        bs.quad = true;
        bool ok = mod_bevel(&in, &out, &bs, true);
        CHECK(ok && out.face_count == 150 && mr_non_quads(&out, 0) == 0, "modificador Bevel com Quad Chamfer: 150 quads (%u)", out.face_count);
        CHECK(in.vert_count == 8, "modificador: a malha de entrada fica igual");
        mesh_free(&in);
        mesh_free(&out);
    }
}

static void test_mr_unbevel(void) {
    printf("Desfazer bevel (Unchamfer)\n");
    static const int all[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    for (int seg = 1; seg <= 4; seg++)
        for (int quad = 0; quad < 2; quad++) {
            Mesh m = { 0 };
            mr_cube(&m);
            mr_select(&m, all, 8);
            BevelParams p = mr_bevel_params(0.25f, seg, quad != 0);
            mesh_bevel(&m, &p);
            uint32_t made = mesh_unbevel(&m);
            CHECK(made == 8 && mr_is_cube(&m, 1e-4f), "unbevel do cubo inteiro (%d segmentos%s): volta ao cubo (%u vértices, %u faces)",
                  seg, quad ? ", quad" : "", m.vert_count, m.face_count);
            bool uv_ok = true;
            for (uint32_t l = 0; l < m.loop_count; l++) uv_ok &= isfinite(m.uv[l][0]) && isfinite(m.uv[l][1]);
            CHECK(uv_ok, "unbevel: UVs válidos");
            mesh_free(&m);
        }
    // a single edge (strip with caps), the top ring (strips welded around the corners)
    static const int edge[2] = { 0, 1 }, top[4] = { 4, 5, 6, 7 };
    for (int seg = 1; seg <= 3; seg += 2) {
        Mesh m = { 0 };
        mr_cube(&m);
        mr_select(&m, edge, 2);
        BevelParams p = mr_bevel_params(0.3f, seg, false);
        mesh_bevel(&m, &p);
        mesh_unbevel(&m);
        CHECK(mr_is_cube(&m, 1e-4f), "unbevel de uma aresta (%d segmentos): volta ao cubo", seg);
        int sel = 0;
        for (uint32_t v = 0; v < m.vert_count; v++) sel += m.vsel[v];
        CHECK(sel == 2, "unbevel: a aresta viva fica selecionada (%d vértices)", sel);
        mesh_free(&m);

        mr_cube(&m);
        mr_select(&m, top, 4);
        p = mr_bevel_params(0.3f, seg + 1, true);
        mesh_bevel(&m, &p);
        mesh_unbevel(&m);
        CHECK(mr_is_cube(&m, 1e-4f), "unbevel do anel do topo (%d segmentos, quad): volta ao cubo", seg + 1);
        mesh_free(&m);
    }
    // without the bevel's marks (a bevel from a file): the selected strip alone
    {
        Mesh m = { 0 };
        mr_cube(&m);
        mr_select(&m, edge, 2);
        BevelParams p = mr_bevel_params(0.3f, 2, false);
        mesh_bevel(&m, &p);
        for (uint32_t f = 0; f < m.face_count; f++) m.fflag[f] &= (uint8_t)~MESH_FACE_BEVEL;
        mesh_unbevel(&m);
        CHECK(mr_is_cube(&m, 1e-4f), "unbevel sem as marcas do bevel (só a seleção): volta ao cubo");
        mesh_free(&m);
    }
    // nothing selected that is a bevel: nothing happens
    {
        Mesh m = { 0 };
        mr_cube(&m);
        CHECK(mesh_unbevel(&m) == 0 && m.vert_count == 8, "unbevel sem seleção: nada muda");
        mesh_free(&m);
    }
}

static void test_mr_rebevel(void) {
    printf("Chanfro <-> filete e largura (Rebevel)\n");
    static const int edge[2] = { 0, 1 };
    Mesh m = { 0 };
    mr_cube(&m);
    mr_select(&m, edge, 2);
    BevelParams p = mr_bevel_params(0.2f, 1, false);
    mesh_bevel(&m, &p);
    Mesh chamfer = { 0 };
    mesh_copy(&chamfer, &m);
    float w = 0.0f;
    int seg = 0;
    bool ok = mesh_bevel_measure(&m, &w, &seg);
    CHECK(ok && fabsf(w - 0.2f * sqrtf(2.0f)) < 1e-4f && seg == 1, "medida do chanfro: largura %.4f (0,2828), %d segmento", w, seg);
    // chamfer -> fillet (4 segments, the same width)
    BevelParams f = mr_bevel_params(0.0f, 4, false);
    uint32_t made = mesh_rebevel(&m, &f);
    CHECK(made > 0 && m.face_count == 10, "chanfro -> filete de 4 segmentos: 10 faces (%u)", m.face_count);
    ok = mesh_bevel_measure(&m, &w, &seg);
    CHECK(ok && fabsf(w - 0.2f * sqrtf(2.0f)) < 1e-4f && seg == 4, "filete: mesma largura %.4f, %d segmentos", w, seg);
    // the fillet's middle bulges out of the chord (round), toward the old edge
    bool bulge = false;
    for (uint32_t v = 0; v < m.vert_count; v++)
        if (m.co[v].y < -0.85f && m.co[v].z < -0.85f && m.co[v].y + m.co[v].z < -1.82f) bulge = true;
    CHECK(bulge, "filete arredondado (pontos fora da corda)");
    // fillet -> chamfer: back to the first chamfer
    BevelParams c = mr_bevel_params(0.0f, 1, false);
    mesh_rebevel(&m, &c);
    bool same = m.vert_count == chamfer.vert_count && m.face_count == chamfer.face_count;
    for (uint32_t v = 0; v < m.vert_count && same; v++) {
        bool found = false;
        for (uint32_t u = 0; u < chamfer.vert_count && !found; u++) found = v3_len(v3_sub(m.co[v], chamfer.co[u])) < 1e-4f;
        same = found;
    }
    CHECK(same, "filete -> chanfro: volta ao chanfro de antes (ida e volta)");
    // a new width
    BevelParams wd = mr_bevel_params(0.5f, 0, false);
    wd.offset_type = BEVEL_WIDTH;
    mesh_rebevel(&m, &wd);
    ok = mesh_bevel_measure(&m, &w, &seg);
    CHECK(ok && fabsf(w - 0.5f) < 1e-4f && seg == 1, "largura nova: %.4f (0,5), %d segmento", w, seg);
    // Quad Chamfer kept through a rebevel of the whole cube
    static const int all[8] = { 0, 1, 2, 3, 4, 5, 6, 7 };
    mr_cube(&m);
    mr_select(&m, all, 8);
    p = mr_bevel_params(0.2f, 1, false);
    mesh_bevel(&m, &p);
    BevelParams q = mr_bevel_params(0.0f, 3, true);
    mesh_rebevel(&m, &q);
    CHECK(m.face_count == 150 && mr_non_quads(&m, 0) == 0, "chanfro do cubo -> filete quad de 3 segmentos: 150 quads (%u)", m.face_count);
    mesh_free(&chamfer);
    mesh_free(&m);
}

// A bar of 11 square rings (half size 0.5) along Z from 0 to 10 with side faces, an object at the origin, in Edit Mode.
static int mr_bar_scene(Scene* s) {
    scene_init_empty(s);
    int mi = scene_alloc_mesh(s);
    Mesh* m = &s->meshes[mi];
    static const float sq[4][2] = { { -0.5f, -0.5f }, { 0.5f, -0.5f }, { 0.5f, 0.5f }, { -0.5f, 0.5f } };
    for (int k = 0; k <= 10; k++)
        for (int i = 0; i < 4; i++) mesh_add_vert(m, v3(sq[i][0], sq[i][1], (float)k));
    for (int k = 0; k < 10; k++)
        for (int i = 0; i < 4; i++) {
            uint32_t f[4] = { (uint32_t)(4 * k + i), (uint32_t)(4 * k + (i + 1) % 4), (uint32_t)(4 * (k + 1) + (i + 1) % 4),
                              (uint32_t)(4 * (k + 1) + i) };
            mesh_add_face(m, f, 4);
        }
    mesh_rebuild(m);
    m->refcount = 1;
    Object* o = scene_new_object(s, OBJ_MESH, "Barra", v3(0, 0, 0));
    o->mesh = mi;
    o->selected = true;
    s->active = s->object_count - 1;
    scene_update_world(s);
    mesh_select_all(m, true);
    return s->active;
}

static void mr_xf_rotate(View3D* v, const Xform* x, vec3 axis, float ang) {
    view3d_modal_begin(v, MODAL_ROTATE, x->center, 0, 0);
    v->xf_rot = mat4_rot_axis(axis, ang);
    v->xf_turn_axis = axis;
    v->xf_turn_angle = ang;
}

static void test_mr_falloff(void) {
    printf("Falloffs (radial, linear, Twist, Taper)\n");
    static Scene s;
    int obj = mr_bar_scene(&s);
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    float* w = malloc(sizeof *w * m->vert_count);
    // linear: full at the start, nothing at the end
    XformFalloff f = { FALLOFF_LINEAR, FALLOFF_LIN, 1.0f, v3(0, 0, 0), v3(0, 0, 10) };
    uint32_t reach = xform_falloff_weights(&f, m, mat4_identity(), w);
    float worst = 0.0f;
    for (uint32_t v = 0; v < m->vert_count; v++) worst = fmaxf(worst, fabsf(w[v] - (1.0f - m->co[v].z / 10.0f)));
    CHECK(worst < 1e-5f && reach == 40, "linear: peso 1 - z/10 nos selecionados (%g, %u)", worst, reach);
    f.shape = FALLOFF_SMOOTH;
    xform_falloff_weights(&f, m, mat4_identity(), w);
    CHECK(fabsf(w[4 * 5] - 0.5f) < 1e-5f && fabsf(w[4 * 2] - 0.896f) < 1e-3f, "linear suave: 0,5 no meio, 0,896 a 20%% (%g %g)",
          w[20], w[8]);
    // radial: the ring at z = 0 selected, radius 3
    mesh_select_all(m, false);
    for (int i = 0; i < 4; i++) m->vsel[i] = true;
    XformFalloff r = { FALLOFF_RADIAL, FALLOFF_LIN, 3.0f, v3(0, 0, 0), v3(0, 0, 0) };
    reach = xform_falloff_weights(&r, m, mat4_identity(), w);
    CHECK(reach == 12 && fabsf(w[4] - 2.0f / 3.0f) < 1e-5f && fabsf(w[8] - 1.0f / 3.0f) < 1e-5f && w[12] == 0.0f,
          "radial: 1 nos selecionados, 2/3 a 1 m, 1/3 a 2 m, 0 a 3 m (%u: %g %g %g)", reach, w[4], w[8], w[12]);

    View3D v;
    view3d_init(&v);
    view3d_set_rect(&v, 0, 30, 1280, 720, 1, 1);
    view3d_update(&v);
    s.pivot_point = PIVOT_MEDIAN;
    s.orientation = ORIENT_GLOBAL;
    // the radial falloff in a move: the ring at z = 1 moves 2/3, then cancel puts everything back
    {
        XformCtx c = { &s, MODE_EDIT, obj, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
        c.falloff = &r;
        Xform x;
        memset(&x, 0, sizeof x);
        bool ok = xform_begin(&x, &c, MODAL_GRAB);
        CHECK(ok && x.moved_count == 12, "radial: o mover leva os 12 vértices alcançados (%u)", x.moved_count);
        view3d_modal_begin(&v, MODAL_GRAB, x.center, 0, 0);
        v.xf_delta = v3(1, 0, 0);
        xform_apply(&x, &c, &v);
        CHECK(fabsf(m->co[0].x - 0.5f) < 1e-5f && fabsf(m->co[4].x - (-0.5f + 2.0f / 3.0f)) < 1e-5f && m->co[12].x == -0.5f,
              "radial: selecionado anda 1, a 1 m anda 2/3, a 3 m fica (%g %g %g)", m->co[0].x, m->co[4].x, m->co[12].x);
        xform_restore(&x, &c);
        view3d_modal_finish(&v);
        CHECK(m->co[4].x == -0.5f && m->co[0].x == -0.5f, "radial: cancelar volta tudo");
        xform_free(&x);
    }
    // Twist: rotate 90 and 270 degrees about Z with the linear falloff from z = 0 (all) to z = 10 (none)
    mesh_select_all(m, true);
    f.shape = FALLOFF_LIN;
    for (int t = 0; t < 2; t++) {
        float ang = TL_DEG2RAD(t ? 270.0f : 90.0f);
        XformCtx c = { &s, MODE_EDIT, obj, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
        c.falloff = &f;
        Xform x;
        memset(&x, 0, sizeof x);
        xform_begin(&x, &c, MODAL_ROTATE);
        mr_xf_rotate(&v, &x, v3(0, 0, 1), ang);
        xform_apply(&x, &c, &v);
        // vertex 2 of ring 5 (0.5, 0.5, 5) turns by half the angle about the Z axis through (0, 0, 5)
        float a5 = 0.5f * ang + TL_DEG2RAD(45.0f), r2 = sqrtf(0.5f);
        vec3 p5 = m->co[4 * 5 + 2], p0 = m->co[2], p10 = m->co[40 + 2];
        float a0 = ang + TL_DEG2RAD(45.0f);
        CHECK(fabsf(p5.x - r2 * cosf(a5)) < 1e-4f && fabsf(p5.y - r2 * sinf(a5)) < 1e-4f && fabsf(p5.z - 5.0f) < 1e-5f,
              "Twist %.0f graus: o meio gira a metade (%g %g)", TL_RAD2DEG(ang), p5.x, p5.y);
        CHECK(fabsf(p0.x - r2 * cosf(a0)) < 1e-4f && fabsf(p0.y - r2 * sinf(a0)) < 1e-4f, "Twist %.0f graus: o começo gira tudo",
              TL_RAD2DEG(ang));
        CHECK(fabsf(p10.x - 0.5f) < 1e-5f && fabsf(p10.y - 0.5f) < 1e-5f, "Twist %.0f graus: o fim fica", TL_RAD2DEG(ang));
        xform_restore(&x, &c);
        view3d_modal_finish(&v);
        xform_free(&x);
    }
    // Taper: scale x2 on the XY plane with the linear falloff
    {
        XformCtx c = { &s, MODE_EDIT, obj, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
        c.falloff = &f;
        Xform x;
        memset(&x, 0, sizeof x);
        xform_begin(&x, &c, MODAL_SCALE);
        view3d_modal_begin(&v, MODAL_SCALE, x.center, 0, 0);
        int types[2];
        vec3 axes[2][3];
        xform_orientation_slots(&c, types, axes);
        view3d_modal_set_orientations(&v, types, axes);
        v.xf_factor = 2.0f;
        v.xf_scale = v3(2, 2, 1);
        v.plane = 2;
        v.xf_axes = true;
        xform_apply(&x, &c, &v);
        vec3 p0 = m->co[2], p5 = m->co[22], p10 = m->co[42];
        CHECK(fabsf(p0.x - 1.0f) < 1e-5f && fabsf(p5.x - 0.75f) < 1e-5f && fabsf(p10.x - 0.5f) < 1e-5f && fabsf(p5.z - 5.0f) < 1e-5f,
              "Taper: x 1 no começo, 0,75 no meio, 0,5 no fim (%g %g %g)", p0.x, p5.x, p10.x);
        xform_restore(&x, &c);
        view3d_modal_finish(&v);
        v.plane = -1;
        xform_free(&x);
    }
    free(w);
}

static void test_mr_action_center(void) {
    printf("Centro da ação pelo clique\n");
    static Scene s;
    int obj = mr_bar_scene(&s);
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    vec3 co, axes[3];
    bool hit = xform_click_center(m, mat4_identity(), v3(0.1f, -5, 5.2f), v3(0, 1, 0), &co, axes);
    CHECK(hit && fabsf(co.x - 0.1f) < 1e-5f && fabsf(co.y + 0.5f) < 1e-5f && fabsf(co.z - 5.2f) < 1e-5f,
          "clique na face da frente: ponto (0,1 -0,5 5,2) (%g %g %g)", co.x, co.y, co.z);
    CHECK(fabsf(fabsf(axes[2].y) - 1.0f) < 1e-5f && fabsf(v3_dot(axes[0], axes[2])) < 1e-5f && fabsf(v3_dot(axes[1], axes[2])) < 1e-5f,
          "clique: eixo Z = normal da face, X e Y perpendiculares");
    CHECK(!xform_click_center(m, mat4_identity(), v3(5, -5, 5), v3(0, 1, 0), &co, axes), "clique fora da malha: nada");
    View3D v;
    view3d_init(&v);
    s.pivot_point = PIVOT_CLICK;
    s.orientation = ORIENT_GLOBAL;
    XformCtx c = { &s, MODE_EDIT, obj, SELECT_VERTEX, &v, XF_ACTIVE_NONE, 0 };
    vec3 center;
    xform_center(&c, PIVOT_CLICK, &center);
    CHECK(fabsf(center.z - 5.0f) < 1e-5f && fabsf(center.y) < 1e-5f, "sem clique: o mediano");
    xform_click_center(m, mat4_identity(), v3(0.1f, -5, 5.2f), v3(0, 1, 0), &c.click_co, c.click_axes);
    c.click_ok = true;
    xform_center(&c, PIVOT_CLICK, &center);
    CHECK(v3_len(v3_sub(center, c.click_co)) < 1e-6f, "com o clique: o centro é o ponto clicado");
    int types[2];
    vec3 ax[2][3];
    xform_orientation_slots(&c, types, ax);
    CHECK(types[0] == ORIENT_NORMAL && fabsf(fabsf(ax[0][2].y) - 1.0f) < 1e-5f, "com o clique: os eixos da transformação são os do ponto");
    Xform x;
    memset(&x, 0, sizeof x);
    xform_begin(&x, &c, MODAL_SCALE);
    CHECK(v3_len(v3_sub(x.center, c.click_co)) < 1e-6f, "a transformação usa o centro clicado");
    xform_free(&x);
}

static void test_mrchanfro_all(void) {
    test_mr_quad_chamfer();
    test_mr_unbevel();
    test_mr_rebevel();
    test_mr_falloff();
    test_mr_action_center();
}

static int test_mrchanfro_main(int argc, char** argv) {
    (void)argc, (void)argv;
    test_mrchanfro_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

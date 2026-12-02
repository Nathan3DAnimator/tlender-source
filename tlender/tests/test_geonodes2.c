// Plan items P2, M2d, M2e (`tlender_tests geonodes`, after test_geonodes.c): the Wrangle node (an expression per element,
// compiled) with the per-node cache; the initial set of geometry nodes; the trees through the .blend. Included by
// test_core.c after test_geonodes.c (its helpers: gn_find_node, gn_grid_object, gn_modifier).
#include "geowrangle.h"
#include "sim.h"

// --- P2: the Wrangle ---------------------------------------------------------------------------------------------

static int gw_width(void* user, const char* name) {
    (void)user;
    if (strcmp(name, "P") == 0 || strcmp(name, "N") == 0 || strcmp(name, "cor") == 0) return 3;
    if (strcmp(name, "peso") == 0) return 1;
    return 0;
}

static bool gw_fails(const char* src, const char* expect_in_msg) {
    char e[160] = "";
    WrangleProg* p = wrangle_compile(src, gw_width, NULL, e, sizeof e);
    bool ok = !p && strstr(e, expect_in_msg) != NULL && strstr(e, "coluna") != NULL;
    if (!ok) printf("    \"%s\" -> \"%s\"\n", src, e);
    wrangle_free(p);
    return ok;
}

static int gw_slot(const WrangleProg* p, const char* name) {
    for (int i = 0; i < wrangle_slot_count(p); i++)
        if (strcmp(wrangle_slot(p, i)->name, name) == 0) return i;
    return -1;
}

static void test_geonodes_p2(void) {
    printf("P2: Wrangle (expressão por elemento) e cache por node\n");
    // 1. The language: errors with their place
    CHECK(gw_fails("@P = foo(1)", "Função desconhecida") && gw_fails("@P = x", "Variável não definida") &&
              gw_fails("@h = @nada", "O atributo não existe") && gw_fails("@N = @P", "Só de leitura") &&
              gw_fails("@peso = @P", "Um vetor não cabe num número") && gw_fails("@peso.x = 1", "Componente só de vetor") &&
              gw_fails("@P = (1 + 2", "Era esperado") && gw_fails("@P = @P $ 2", "Caractere inesperado") &&
              gw_fails("@P = @P < 1", "Comparações"),
          "erros de compilação com a mensagem e a coluna");
    // 2. Running: numbers, vectors, locals, components, ternary, inputs, a new attribute, the selection
    char e[160] = "";
    WrangleProg* p = wrangle_compile("h = length(@P); @P.z += 1\n@peso = @index * 10 + A; @novo = h > 1 ? vec(1, 2, 3) : V * 2;; @cor *= 0.5",
                                     gw_width, NULL, e, sizeof e);
    CHECK(p != NULL, "compila (%s), %d instruções", e, wrangle_instruction_count(p));
    if (p) {
        int sp = gw_slot(p, "P"), sw = gw_slot(p, "peso"), sn = gw_slot(p, "novo"), sc = gw_slot(p, "cor"), sa = gw_slot(p, "#A"),
            sv = gw_slot(p, "#V");
        CHECK(sp >= 0 && sw >= 0 && sn >= 0 && sc >= 0 && sa >= 0 && sv >= 0 && wrangle_slot(p, sp)->read && wrangle_slot(p, sp)->write &&
                  !wrangle_slot(p, sw)->read && wrangle_slot(p, sn)->width == 3 && !wrangle_slot(p, sn)->exists && wrangle_slot(p, sc)->read,
              "o que o programa lê e escreve: P (lê e escreve), peso (só escreve), novo (vetor novo), cor, A e V");
        float data[WRANGLE_MAX_SLOTS][3 * 4];
        float* ptr[WRANGLE_MAX_SLOTS];
        memset(data, 0, sizeof data);
        for (int i = 0; i < WRANGLE_MAX_SLOTS; i++) ptr[i] = data[i];
        float pos[3][3] = { { 0.5f, 0, 0 }, { 3, 4, 0 }, { 0, 0, 2 } };
        for (int i = 0; i < 3; i++) {
            memcpy(&data[sp][i * 4], pos[i], sizeof pos[i]);
            data[sa][i * 4] = 0.25f;
            data[sv][i * 4] = 1, data[sv][i * 4 + 1] = -1, data[sv][i * 4 + 2] = 0.5f;
            data[sc][i * 4] = 0.8f, data[sc][i * 4 + 1] = 0.6f, data[sc][i * 4 + 2] = 0.4f, data[sc][i * 4 + 3] = 1.0f;
            data[sw][i * 4] = -7.0f; // the old value, kept where the selection is off
        }
        float sel[3 * 4] = { 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0 };
        bool ran = wrangle_run(p, ptr, sel, 3);
        CHECK(ran && data[sp][2] == 1.0f && data[sp][0] == 0.5f && data[sp][8 + 2] == 3.0f && data[sp][4 + 2] == 0.0f,
              "@P.z += 1 nos selecionados (0 e 2), o 1 fica (z %.2f %.2f %.2f)", data[sp][2], data[sp][6], data[sp][10]);
        CHECK(data[sw][0] == 0.25f && data[sw][4] == -7.0f && data[sw][8] == 20.25f, "@peso = @index * 10 + A (%.2f %.2f %.2f)", data[sw][0],
              data[sw][4], data[sw][8]);
        CHECK(data[sn][0] == 2 && data[sn][1] == -2 && data[sn][2] == 1 && data[sn][8] == 1 && data[sn][9] == 2 && data[sn][10] == 3,
              "ternário com vetores: V * 2 onde |P| <= 1, vec(1, 2, 3) onde > 1");
        CHECK(fabsf(data[sc][0] - 0.4f) < 1e-6f && data[sc][3] == 1.0f && data[sc][4] == 0.8f, "@cor *= 0.5 (o alfa fica)");
        wrangle_free(p);
    }
    // the functions against C's
    p = wrangle_compile("@peso = sin(1) + pow(2, 3) + clamp(5, 0, 2) + mix(0, 10, 0.25) + dot(vec(1,2,3), vec(4,5,6)) + fract(-0.25) + 7 % 4 + 1 / 0",
                        gw_width, NULL, e, sizeof e);
    float w1[4] = { 0 }, *wp[WRANGLE_MAX_SLOTS] = { w1 };
    bool r1 = p && wrangle_run(p, wp, NULL, 1);
    float want = sinf(1) + 8 + 2 + 2.5f + 32 + 0.75f + 3 + 0;
    CHECK(r1 && fabsf(w1[0] - want) < 1e-5f, "funções: %.5f (C: %.5f; divisão por zero dá zero)", w1[0], want);
    wrangle_free(p);

    // 3. In the tree: the Wrangle moves the cube's vertices as Transform's scale does; the noise is the Noise Texture's
    static Scene s;
    scene_init_empty(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int mi;
    NodeTree* t = gn_modifier(&s, cube, "Wrangle", &mi);
    int in = gn_find_node(t, GEO_NODE_GROUP_INPUT), out = gn_find_node(t, GEO_NODE_GROUP_OUTPUT);
    int wr = nodetree_add_node(t, GEO_NODE_WRANGLE, 0, 0);
    nodetree_link(t, in, 0, wr, 0);
    nodetree_link(t, wr, 0, out, 0);
    const NodeDef* wd = node_def(GEO_NODE_WRANGLE);
    CHECK(wd && wd->nin == 5 && wd->nout == 1 && geonode_type_supported(GEO_NODE_WRANGLE) && t->nodes[wr].image[0] == 0, "node Wrangle: Geometria, Seleção, A, B, V");
    scene_evaluate(&s, -1);
    const Mesh* base = &s.meshes[s.objects[cube].mesh];
    const Mesh* d = object_eval_mesh(&s, &s.objects[cube]);
    CHECK(gn_same_mesh(d, base), "sem expressão a malha passa");
    snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@P = @P * vec(2, 3, 1) + V");
    t->nodes[wr].in[4][2] = 0.5f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    float worst = d && d->vert_count == base->vert_count ? 0.0f : 1.0f;
    for (uint32_t v = 0; d && v < d->vert_count && v < base->vert_count; v++) {
        vec3 w = v3(base->co[v].x * 2, base->co[v].y * 3, base->co[v].z + 0.5f);
        worst = fmaxf(worst, v3_len(v3_sub(d->co[v], w)));
    }
    CHECK(worst < 1e-6f, "@P = @P * vec(2, 3, 1) + V (erro %.2g)", worst);
    // an error in the expression: the mesh passes and the panel says why
    snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@P = @P +");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    d = object_eval_mesh(&s, &s.objects[cube]);
    const char* msg = geonodes_last_error(&s, cube, s.mods.items[mi].name);
    CHECK(gn_same_mesh(d, base) && strstr(msg, "coluna") != NULL, "erro na expressão: a malha passa e o painel diz \"%s\"", msg);
    // a face attribute: the domain menu
    snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@lado = @index; @P = @P");
    t->nodes[wr].prop[0] = GEO_DOMAIN_FACE;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    msg = geonodes_last_error(&s, cube, s.mods.items[mi].name);
    CHECK(strstr(msg, "Ponto") != NULL, "@P só no domínio Ponto: \"%s\"", msg);
    snprintf(t->nodes[wr].image, sizeof t->nodes[wr].image, "%s", "@lado = @index * 2 + B");
    t->nodes[wr].in[3][0] = 1.0f;
    bool pass = false;
    Geometry* g = geonodes_evaluate(&s, cube, &s.mods.items[mi], base, &pass, NULL, 0);
    const GeoAttr* lado = g ? geometry_attr_find(g, GEO_COMP_MESH, "lado") : NULL;
    CHECK(lado && lado->domain == GEO_DOMAIN_FACE && lado->type == GEO_ATTR_FLOAT && lado->count == 6 && ((float*)lado->data)[5] == 11.0f,
          "@lado = @index * 2 + B no domínio Face: atributo Float de face (face 5: %.1f)", lado ? ((float*)lado->data)[5] : -1.0f);
    geometry_unref(g);
    t->nodes[wr].prop[0] = GEO_DOMAIN_POINT;

    // 4. A million points moved by noise, timed; the same by nodes (Set Position, Noise, Math, Combine XYZ) gives the
    // same positions
    int big = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    Mesh* bm = &s.meshes[s.objects[big].mesh];
    mesh_reset(bm);
    for (int y = 0; y < 1000; y++)
        for (int x = 0; x < 1000; x++) mesh_add_vert(bm, v3((float)x * 0.01f - 5.0f, (float)y * 0.01f - 5.0f, 0.0f));
    mesh_rebuild(bm);
    int mw, mn;
    NodeTree* tw = gn_modifier(&s, big, "Milhao", &mw);
    int win = gn_find_node(tw, GEO_NODE_GROUP_INPUT), wout = gn_find_node(tw, GEO_NODE_GROUP_OUTPUT);
    int bwr = nodetree_add_node(tw, GEO_NODE_WRANGLE, 0, 0);
    snprintf(tw->nodes[bwr].image, sizeof tw->nodes[bwr].image, "%s", "@P.z += noise(@P * 4) - 0.5");
    int btr = nodetree_add_node(tw, GEO_NODE_TRANSFORM, 200, 0);
    nodetree_link(tw, win, 0, btr, 0); // Transform first, then the Wrangle: changing the expression keeps the Transform cached
    nodetree_link(tw, btr, 0, bwr, 0);
    nodetree_link(tw, bwr, 0, wout, 0);
    tw->nodes[btr].in[1][0] = 0.25f;
    mods_touch(&s);
    scene_evaluate(&s, -1);
    GeoNodesStats s1 = { 0 }, s2 = { 0 }, s3 = { 0 };
    geonodes_last_stats(&s, big, s.mods.items[mw].name, &s1);
    const Mesh* bd = object_eval_mesh(&s, &s.objects[big]);
    uint32_t probe = 123457;
    float zw = bd && bd->vert_count == 1000000 ? bd->co[probe].z : -9.0f;
    vec3 pp = v3(bm->co[probe].x + 0.25f, bm->co[probe].y, 0.0f);
    TexResult tr = tex_noise(3, NOISE_FBM, true, v3_scale(pp, 4.0f), 0, 1, 2, 0.5f, 2, 0, 1, 0, false);
    CHECK(bd && bd->vert_count == 1000000 && fabsf(zw - (tr.fac - 0.5f)) < 1e-6f, "1 milhão de pontos: z = ruído - 0,5 (%.6f = %.6f)", zw,
          tr.fac - 0.5f);
    // only the expression changes: the Transform comes from the cache
    snprintf(tw->nodes[bwr].image, sizeof tw->nodes[bwr].image, "%s", "@P.z += (noise(@P * 4) - 0.5) * 2");
    mods_touch(&s);
    scene_evaluate(&s, -1);
    geonodes_last_stats(&s, big, s.mods.items[mw].name, &s2);
    bd = object_eval_mesh(&s, &s.objects[big]);
    float zw2 = bd ? bd->co[probe].z : 0.0f;
    CHECK(s2.ran == 1 && s2.reused == 1 && fabsf(zw2 - 2.0f * (tr.fac - 0.5f)) < 1e-6f,
          "mudar só a expressão recalcula só o Wrangle (%d rodou, %d do cache)", s2.ran, s2.reused);
    // the same by nodes, on another modifier of a copy of the points
    int big2 = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    mesh_copy(&s.meshes[s.objects[big2].mesh], bm);
    NodeTree* tn = gn_modifier(&s, big2, "MilhaoNodes", &mn);
    int nin = gn_find_node(tn, GEO_NODE_GROUP_INPUT), nout = gn_find_node(tn, GEO_NODE_GROUP_OUTPUT);
    int ntr = nodetree_add_node(tn, GEO_NODE_TRANSFORM, -400, 0);
    int nsp = nodetree_add_node(tn, GEO_NODE_SET_POSITION, 0, 0);
    int nnz = nodetree_add_node(tn, NODE_TEX_NOISE, -400, 200);
    int nsub = nodetree_add_node(tn, NODE_MATH, -250, 200);
    int ncb = nodetree_add_node(tn, NODE_COMBINE_XYZ, -100, 200);
    tn->nodes[ntr].in[1][0] = 0.25f;
    tn->nodes[nnz].in[2][0] = 4.0f; // Scale 4 (the Vector unlinked: the position)
    tn->nodes[nsub].prop[0] = MATH_SUBTRACT;
    tn->nodes[nsub].in[1][0] = 0.5f;
    nodetree_link(tn, nin, 0, ntr, 0);
    nodetree_link(tn, ntr, 0, nsp, 0);
    nodetree_link(tn, nnz, 0, nsub, 0);
    nodetree_link(tn, nsub, 0, ncb, 2);
    nodetree_link(tn, ncb, 0, nsp, 3);
    nodetree_link(tn, nsp, 0, nout, 0);
    snprintf(tw->nodes[bwr].image, sizeof tw->nodes[bwr].image, "%s", "@P.z += noise(@P * 4) - 0.5");
    geonodes_set_cache(false); // both timed whole
    mods_touch(&s);
    scene_evaluate(&s, -1);
    geonodes_last_stats(&s, big, s.mods.items[mw].name, &s3);
    GeoNodesStats sn = { 0 };
    geonodes_last_stats(&s, big2, s.mods.items[mn].name, &sn);
    geonodes_set_cache(true);
    bd = object_eval_mesh(&s, &s.objects[big]);
    const Mesh* nd = object_eval_mesh(&s, &s.objects[big2]);
    float diff = bd && nd && bd->vert_count == nd->vert_count ? 0.0f : 1.0f;
    for (uint32_t v = 0; diff < 1.0f && v < bd->vert_count; v += 997) diff = fmaxf(diff, v3_len(v3_sub(bd->co[v], nd->co[v])));
    printf("  medida: 1.000.000 de pontos, @P.z += noise(@P * 4) - 0.5: Wrangle %.1f ms (primeira avaliação %.1f ms, com a cópia de "
           "entrada); os mesmos nodes (Definir posição, Ruído, Matemática, Combinar XYZ) %.1f ms; %d threads\n",
           s3.ms, s1.ms, sn.ms, tl_pool_threads());
    CHECK(diff < 1e-6f, "o Wrangle e os nodes dão as mesmas posições (diferença %.2g)", diff);
    scene_clear(&s);
}

// --- M2d: the initial set of nodes -------------------------------------------------------------------------------

#include "geonodes_mesh.h"

// What the reference graphs measure (tools/geonodes_ref.py does the same in Blender).
typedef struct GnStats {
    char name[48];
    int verts, edges, faces;
    double bmin[3], bmax[3], cen[3], area, volume, attr;
} GnStats;

static void gn_stats(const Geometry* g, GnStats* st) {
    Mesh m;
    memset(&m, 0, sizeof m);
    mesh_reset(&m);
    geometry_to_mesh(g, &m);
    st->verts = (int)m.vert_count;
    st->edges = (int)(m.edge_count + m.loose_count);
    st->faces = (int)m.face_count;
    for (int k = 0; k < 3; k++) st->bmin[k] = m.vert_count ? 1e30 : 0, st->bmax[k] = m.vert_count ? -1e30 : 0, st->cen[k] = 0;
    for (uint32_t v = 0; v < m.vert_count; v++) {
        double p[3] = { m.co[v].x, m.co[v].y, m.co[v].z };
        for (int k = 0; k < 3; k++) {
            if (p[k] < st->bmin[k]) st->bmin[k] = p[k];
            if (p[k] > st->bmax[k]) st->bmax[k] = p[k];
            st->cen[k] += p[k] / m.vert_count;
        }
    }
    st->area = st->volume = 0;
    for (uint32_t f = 0; f < m.face_count; f++) {
        const uint32_t* lv = m.loops + m.face_start[f];
        uint32_t n = m.face_size[f];
        double nx = 0, ny = 0, nz = 0; // Newell's normal: twice the polygon's area
        for (uint32_t k = 0; k < n; k++) {
            vec3 a = m.co[lv[k]], b = m.co[lv[(k + 1) % n]];
            nx += (double)(a.y - b.y) * (a.z + b.z), ny += (double)(a.z - b.z) * (a.x + b.x), nz += (double)(a.x - b.x) * (a.y + b.y);
            if (k >= 1 && k + 1 < n) { // the fan's signed volumes
                vec3 p0 = m.co[lv[0]], p1 = m.co[lv[k]], p2 = m.co[lv[k + 1]];
                st->volume += (p0.x * ((double)p1.y * p2.z - (double)p1.z * p2.y) - p0.y * ((double)p1.x * p2.z - (double)p1.z * p2.x) +
                               p0.z * ((double)p1.x * p2.y - (double)p1.y * p2.x)) / 6.0;
            }
        }
        st->area += 0.5 * sqrt(nx * nx + ny * ny + nz * nz);
    }
    st->volume = fabs(st->volume);
    st->attr = 0;
    uint32_t np = geometry_domain_size(g, GEO_COMP_MESH, GEO_DOMAIN_POINT);
    float* d = np ? malloc(sizeof(float) * np) : NULL;
    if (d && geometry_attr_read(g, GEO_COMP_MESH, "dist", GEO_DOMAIN_POINT, GEO_ATTR_FLOAT, d))
        for (uint32_t i = 0; i < np; i++) st->attr += d[i] / np;
    free(d);
    mesh_free(&m);
}

static int gadd(NodeTree* t, int type, float x, float y) { return nodetree_add_node(t, type, x, y); }
static void gvec(NodeTree* t, int n, int sock, float x, float y, float z) { t->nodes[n].in[sock][0] = x, t->nodes[n].in[sock][1] = y, t->nodes[n].in[sock][2] = z; }
static bool glink(NodeTree* t, int a, int as, int b, int bs) { return nodetree_link(t, a, as, b, bs); }

// The reference graph `idx` (1 to 10) in t (a new group: Group Input -> Group Output), as tools/geonodes_ref.py builds it.
static bool gn_ref_build(NodeTree* t, int idx) {
    int gi = gn_find_node(t, GEO_NODE_GROUP_INPUT), go = gn_find_node(t, GEO_NODE_GROUP_OUTPUT);
    nodetree_unlink_input(t, go, 0);
    bool ok = true;
    switch (idx) {
    case 1: {
        int grid = gadd(t, GEO_NODE_MESH_GRID, -400, 0), sp = gadd(t, GEO_NODE_SET_POSITION, 200, 0), nz = gadd(t, NODE_TEX_NOISE, -400, 300),
            cb = gadd(t, NODE_COMBINE_XYZ, -150, 300);
        t->nodes[grid].in[0][0] = 2, t->nodes[grid].in[1][0] = 2, t->nodes[grid].in[2][0] = 11, t->nodes[grid].in[3][0] = 11;
        t->nodes[nz].in[2][0] = 2;
        ok = glink(t, grid, 0, sp, 0) && glink(t, nz, 0, cb, 2) && glink(t, cb, 0, sp, 3) && glink(t, sp, 0, go, 0);
        break;
    }
    case 2: {
        int cube = gadd(t, GEO_NODE_MESH_CUBE, -300, 0), sd = gadd(t, GEO_NODE_SUBDIVIDE_MESH, 0, 0);
        gvec(t, cube, 0, 2, 2, 2);
        t->nodes[sd].in[1][0] = 2;
        ok = glink(t, cube, 0, sd, 0) && glink(t, sd, 0, go, 0);
        break;
    }
    case 3: {
        int uv = gadd(t, GEO_NODE_MESH_UV_SPHERE, -300, 0), tr = gadd(t, GEO_NODE_TRANSFORM, 0, 0);
        t->nodes[uv].in[0][0] = 16, t->nodes[uv].in[1][0] = 8, t->nodes[uv].in[2][0] = 1;
        gvec(t, tr, 1, 1, 2, 3), gvec(t, tr, 2, 0.3f, 0, 0.5f), gvec(t, tr, 3, 1, 2, 1);
        ok = glink(t, uv, 0, tr, 0) && glink(t, tr, 0, go, 0);
        break;
    }
    case 4: {
        int ico = gadd(t, GEO_NODE_MESH_ICO_SPHERE, -300, 0), ex = gadd(t, GEO_NODE_EXTRUDE_MESH, 0, 0);
        t->nodes[ico].in[0][0] = 1, t->nodes[ico].in[1][0] = 2;
        t->nodes[ex].in[3][0] = 0.25f, t->nodes[ex].in[4][0] = 0.0f;
        ok = glink(t, ico, 0, ex, 0) && glink(t, ex, 0, go, 0);
        break;
    }
    case 5: {
        int cube = gadd(t, GEO_NODE_MESH_CUBE, -300, 100), cyl = gadd(t, GEO_NODE_MESH_CYLINDER, -300, -200), bo = gadd(t, GEO_NODE_MESH_BOOLEAN, 0, 0);
        gvec(t, cube, 0, 2, 2, 2);
        t->nodes[cyl].in[0][0] = 32, t->nodes[cyl].in[2][0] = 0.5f, t->nodes[cyl].in[3][0] = 3;
        t->nodes[bo].prop[0] = 2;
        ok = glink(t, cube, 0, bo, 0) && glink(t, cyl, 0, bo, 1) && glink(t, bo, 0, go, 0);
        break;
    }
    case 6: {
        int line = gadd(t, GEO_NODE_MESH_LINE, -400, 0), cube = gadd(t, GEO_NODE_MESH_CUBE, -400, -300), iop = gadd(t, GEO_NODE_INSTANCE_ON_POINTS, -100, 0),
            re = gadd(t, GEO_NODE_REALIZE_INSTANCES, 200, 0);
        t->nodes[line].in[0][0] = 5;
        gvec(t, line, 2, 2, 0, 0);
        gvec(t, cube, 0, 0.5f, 0.5f, 0.5f);
        gvec(t, iop, 4, 1, 1, 2);
        ok = glink(t, line, 0, iop, 0) && glink(t, cube, 0, iop, 2) && glink(t, iop, 0, re, 0) && glink(t, re, 0, go, 0);
        break;
    }
    case 7: {
        int c1 = gadd(t, GEO_NODE_CURVE_CIRCLE, -300, 0), c2 = gadd(t, GEO_NODE_CURVE_CIRCLE, -300, -300), cm = gadd(t, GEO_NODE_CURVE_TO_MESH, 0, 0);
        t->nodes[c1].in[0][0] = 16, t->nodes[c1].in[1][0] = 2;
        t->nodes[c2].in[0][0] = 8, t->nodes[c2].in[1][0] = 0.5f;
        ok = glink(t, c1, 0, cm, 0) && glink(t, c2, 0, cm, 1) && glink(t, cm, 0, go, 0);
        break;
    }
    case 8: {
        int grid = gadd(t, GEO_NODE_MESH_GRID, -500, 100), cone = gadd(t, GEO_NODE_MESH_CONE, -500, -200), jn = gadd(t, GEO_NODE_JOIN, -200, 0),
            st = gadd(t, GEO_NODE_STORE_ATTRIBUTE, 100, 0), pos = gadd(t, GEO_NODE_POSITION, -200, -300), ln = gadd(t, NODE_VECTOR_MATH, 0, -300);
        t->nodes[grid].in[0][0] = 1, t->nodes[grid].in[1][0] = 1, t->nodes[grid].in[2][0] = 3, t->nodes[grid].in[3][0] = 3;
        t->nodes[cone].in[0][0] = 32, t->nodes[cone].in[4][0] = 2;
        snprintf(t->nodes[st].image, sizeof t->nodes[st].image, "dist");
        t->nodes[ln].prop[0] = VMATH_LENGTH;
        ok = glink(t, grid, 0, jn, 0) && glink(t, cone, 0, jn, 0) && glink(t, jn, 0, st, 0) && glink(t, pos, 0, ln, 0) && glink(t, ln, 1, st, 2) &&
             glink(t, st, 0, go, 0);
        break;
    }
    case 9: {
        int uv = gadd(t, GEO_NODE_MESH_UV_SPHERE, -700, 200), ico = gadd(t, GEO_NODE_MESH_ICO_SPHERE, -700, -100), sw = gadd(t, GEO_NODE_SWITCH, -450, 0),
            cap = gadd(t, GEO_NODE_CAPTURE_ATTRIBUTE, -200, 0), nrm = gadd(t, GEO_NODE_NORMAL, -450, -300), tr = gadd(t, GEO_NODE_TRANSFORM, 50, 0),
            sc = gadd(t, NODE_VECTOR_MATH, 50, -300), sp = gadd(t, GEO_NODE_SET_POSITION, 300, 0);
        t->nodes[uv].in[0][0] = 12, t->nodes[uv].in[1][0] = 6;
        t->nodes[ico].in[1][0] = 3;
        t->nodes[sw].prop[0] = 2;
        t->nodes[sw].in[0][0] = 1;
        t->nodes[cap].prop[0] = 1, t->nodes[cap].prop[1] = GEO_DOMAIN_POINT;
        gvec(t, tr, 3, 2, 2, 2);
        t->nodes[sc].prop[0] = VMATH_SCALE;
        t->nodes[sc].in[3][0] = 0.1f;
        ok = glink(t, uv, 0, sw, 5) && glink(t, ico, 0, sw, 6) && glink(t, sw, 2, cap, 0) && glink(t, nrm, 0, cap, 2) && glink(t, cap, 0, tr, 0) &&
             glink(t, cap, 2, sc, 0) && glink(t, tr, 0, sp, 0) && glink(t, sc, 0, sp, 3) && glink(t, sp, 0, go, 0);
        break;
    }
    case 10: {
        int grid = gadd(t, GEO_NODE_MESH_GRID, -600, 0), ri = gadd(t, GEO_NODE_REPEAT_INPUT, -350, 0);
        int ro = geonode_after_add(t, ri); // the zone: its Output made and linked, as the Add menu does
        int tr = gadd(t, GEO_NODE_TRANSFORM, -50, 0);
        t->nodes[grid].in[0][0] = 1, t->nodes[grid].in[1][0] = 1, t->nodes[grid].in[2][0] = 2, t->nodes[grid].in[3][0] = 2;
        t->nodes[ri].in[0][0] = 3;
        gvec(t, tr, 1, 0, 0, 1), gvec(t, tr, 3, 1.5f, 1.5f, 1.5f);
        ok = ro >= 0 && glink(t, grid, 0, ri, 1) && glink(t, ri, 1, tr, 0) && glink(t, tr, 0, ro, 0) && glink(t, ro, 0, go, 0);
        break;
    }
    default: ok = false;
    }
    (void)gi;
    return ok;
}

static bool gn_close(double a, double b, double tol) { return fabs(a - b) <= tol * (1.0 + fabs(b)); }

// Evaluates a tree on the scene's object (its own mesh as the input): a new reference, NULL on a problem.
static Geometry* gn_eval(Scene* s, int object, int mod, char* err, int cap) {
    bool pass = false;
    return geonodes_evaluate(s, object, &s->mods.items[mod], &s->meshes[s->objects[object].mesh], &pass, err, cap);
}

static void test_geonodes_m2d(void) {
    printf("M2d: conjunto inicial de nodes e Simulation Zone\n");
    static Scene s;
    scene_init_empty(&s);
    int obj = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    char err[160];
    // 1. The 10 reference graphs against Blender 5.3 (tools/geonodes_ref.py)
    char path[512];
    snprintf(path, sizeof path, "%s/tests/data/geonodes/geonodes_ref.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    CHECK(f != NULL, "referências do Blender 5.3: %s", path);
    int matched = 0, total = 0;
    char line[512];
    while (f && fgets(line, sizeof line, f)) {
        if (line[0] == '#') continue;
        GnStats r;
        memset(&r, 0, sizeof r);
        if (sscanf(line, "%47s %d %d %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf", r.name, &r.verts, &r.edges, &r.faces, &r.bmin[0], &r.bmin[1], &r.bmin[2],
                   &r.bmax[0], &r.bmax[1], &r.bmax[2], &r.cen[0], &r.cen[1], &r.cen[2], &r.area, &r.volume, &r.attr) != 16)
            continue;
        int idx = atoi(r.name + 2);
        total++;
        int mi;
        NodeTree* t = gn_modifier(&s, obj, r.name, &mi);
        bool built = gn_ref_build(t, idx);
        Geometry* g = gn_eval(&s, obj, mi, err, sizeof err);
        GnStats m;
        memset(&m, 0, sizeof m);
        if (g) gn_stats(g, &m);
        geometry_unref(g);
        bool boolean = idx == 5; // another solver: the shape (box, area, volume), not the triangles
        bool ok = built && g && (boolean || (m.verts == r.verts && m.edges == r.edges && m.faces == r.faces));
        for (int k = 0; k < 3 && ok; k++)
            ok = fabs(m.bmin[k] - r.bmin[k]) < 1e-4 && fabs(m.bmax[k] - r.bmax[k]) < 1e-4 && (boolean || fabs(m.cen[k] - r.cen[k]) < 1e-4);
        ok = ok && gn_close(m.area, r.area, boolean ? 1e-3 : 1e-4) && gn_close(m.volume, r.volume, boolean ? 1e-3 : 1e-4) && fabs(m.attr - r.attr) < 1e-4;
        if (ok) matched++;
        else
            printf("    %s: Tlender %d/%d/%d caixa (%.4f %.4f %.4f)-(%.4f %.4f %.4f) centro (%.4f %.4f %.4f) área %.5f volume %.5f atributo %.5f | "
                   "Blender %d/%d/%d (%.4f %.4f %.4f)-(%.4f %.4f %.4f) (%.4f %.4f %.4f) %.5f %.5f %.5f %s\n",
                   r.name, m.verts, m.edges, m.faces, m.bmin[0], m.bmin[1], m.bmin[2], m.bmax[0], m.bmax[1], m.bmax[2], m.cen[0], m.cen[1], m.cen[2], m.area,
                   m.volume, m.attr, r.verts, r.edges, r.faces, r.bmin[0], r.bmin[1], r.bmin[2], r.bmax[0], r.bmax[1], r.bmax[2], r.cen[0], r.cen[1],
                   r.cen[2], r.area, r.volume, r.attr, err);
        mods_remove(&s, mi);
    }
    if (f) fclose(f);
    CHECK(total == 10 && matched == total, "os 10 grafos de referência batem com o Blender 5.3 (%d de %d)", matched, total);

    // 2. Each node on its own
    int mi;
    NodeTree* t = gn_modifier(&s, obj, "Nodes", &mi);
    int go = gn_find_node(t, GEO_NODE_GROUP_OUTPUT);
    GnStats st;
#define GN_RUN(node, sock)                                                                                             \
    (nodetree_link(t, (node), (sock), go, 0), memset(&st, 0, sizeof st), gn_geo = gn_eval(&s, obj, mi, err, sizeof err),          \
     gn_geo ? gn_stats(gn_geo, &st) : (void)0, gn_geo != NULL)
    Geometry* gn_geo = NULL;
    // primitives
    int cube = gadd(t, GEO_NODE_MESH_CUBE, 0, 0);
    t->nodes[cube].in[1][0] = 3, t->nodes[cube].in[2][0] = 3, t->nodes[cube].in[3][0] = 3;
    bool r1 = GN_RUN(cube, 0);
    CHECK(r1 && st.verts == 26 && st.faces == 24 && gn_close(st.volume, 1.0, 1e-5) && gn_close(st.area, 6.0, 1e-5),
          "Cubo 3x3x3: 26 vértices, 24 faces, volume 1 (%d, %d, %.4f)", st.verts, st.faces, st.volume);
    geometry_unref(gn_geo);
    int cyl = gadd(t, GEO_NODE_MESH_CYLINDER, 0, 0);
    bool r2 = GN_RUN(cyl, 0);
    CHECK(r2 && st.verts == 64 && st.faces == 34 && fabs(st.bmin[2] + 1) < 1e-6 && fabs(st.bmax[2] - 1) < 1e-6, "Cilindro: 64 vértices, 34 faces, z de -1 a 1");
    geometry_unref(gn_geo);
    t->nodes[cyl].prop[0] = 2; // triangle fan caps
    bool r3 = GN_RUN(cyl, 0);
    CHECK(r3 && st.verts == 66 && st.faces == 96, "Cilindro com tampas em leque: 66 vértices, 96 faces (%d, %d)", st.verts, st.faces);
    geometry_unref(gn_geo);
    int cone = gadd(t, GEO_NODE_MESH_CONE, 0, 0);
    bool r4 = GN_RUN(cone, 0);
    CHECK(r4 && st.verts == 33 && st.faces == 33 && fabs(st.bmin[2]) < 1e-6 && fabs(st.bmax[2] - 2) < 1e-6, "Cone: 33 vértices, 33 faces, de z 0 a 2 (como o do Blender)");
    geometry_unref(gn_geo);
    t->nodes[cone].in[2][0] = 0.5f, t->nodes[cone].in[1][0] = 2;
    bool r5 = GN_RUN(cone, 0);
    CHECK(r5 && st.verts == 96 && st.faces == 66, "Tronco de cone com 2 segmentos: 96 vértices, 66 faces (%d, %d; Blender: 96, 66)", st.verts, st.faces);
    geometry_unref(gn_geo);
    int ico = gadd(t, GEO_NODE_MESH_ICO_SPHERE, 0, 0);
    bool r6 = GN_RUN(ico, 0);
    CHECK(r6 && st.verts == 12 && st.faces == 20, "Icoesfera com Subdivisões 1: o icosaedro (12, 20)");
    geometry_unref(gn_geo);
    int circ = gadd(t, GEO_NODE_MESH_CIRCLE, 0, 0);
    bool r7 = GN_RUN(circ, 0);
    int e_none = st.edges, f_none = st.faces;
    geometry_unref(gn_geo);
    t->nodes[circ].prop[0] = 2;
    bool r8 = GN_RUN(circ, 0);
    CHECK(r7 && r8 && e_none == 32 && f_none == 0 && st.verts == 33 && st.faces == 32 && gn_close(st.area, 32 * 0.5 * sin(2 * 3.14159265358979 / 32), 1e-5),
          "Círculo de malha: 32 arestas sem tampa; em leque 33 vértices e 32 triângulos");
    geometry_unref(gn_geo);
    int ml = gadd(t, GEO_NODE_MESH_LINE, 0, 0);
    bool r9 = GN_RUN(ml, 0);
    CHECK(r9 && st.verts == 10 && st.edges == 9 && fabs(st.bmax[2] - 9) < 1e-6, "Linha de malha: 10 vértices, 9 arestas, até z 9");
    geometry_unref(gn_geo);
    // curves
    int cl = gadd(t, GEO_NODE_CURVE_LINE, 0, 0), cc = gadd(t, GEO_NODE_CURVE_CIRCLE, 0, 0), ctm = gadd(t, GEO_NODE_CURVE_TO_MESH, 0, 0);
    gvec(t, cl, 1, 0, 0, 4);
    t->nodes[cc].in[0][0] = 8, t->nodes[cc].in[1][0] = 0.5f;
    nodetree_link(t, cl, 0, ctm, 0);
    bool r10 = GN_RUN(ctm, 0);
    CHECK(r10 && st.verts == 2 && st.edges == 1 && st.faces == 0, "Curva para malha sem perfil: as arestas da curva (%d, %d)", st.verts, st.edges);
    geometry_unref(gn_geo);
    nodetree_link(t, cc, 0, ctm, 1);
    t->nodes[ctm].in[3][0] = 1; // Fill Caps
    bool r11 = GN_RUN(ctm, 0);
    CHECK(r11 && st.verts == 16 && st.faces == 10 && gn_close(st.volume, 4.0 * 8 * 0.5 * 0.25 * sin(2 * 3.14159265358979 / 8), 1e-5) &&
              fabs(st.bmax[2] - 4) < 1e-6,
          "Curva para malha: linha de 4 com perfil de 8 lados e tampas: 16 vértices, 10 faces, volume do prisma (%.5f)", st.volume);
    geometry_unref(gn_geo);
    // extrude: vertices, edges, individual faces, and the Top field
    int grid = gadd(t, GEO_NODE_MESH_GRID, 0, 0), ex = gadd(t, GEO_NODE_EXTRUDE_MESH, 0, 0);
    nodetree_link(t, grid, 0, ex, 0);
    t->nodes[ex].prop[0] = 0;
    bool r12 = GN_RUN(ex, 0);
    CHECK(r12 && st.verts == 18 && st.faces == 4 && st.edges == 12 + 9 && fabs(st.bmax[2] - 1) < 1e-6,
          "Extrudar vértices da grade 3x3: 9 vértices novos na normal, 9 arestas (%d, %d)", st.verts, st.edges);
    geometry_unref(gn_geo);
    t->nodes[ex].prop[0] = 1;
    bool r13 = GN_RUN(ex, 0);
    CHECK(r13 && st.verts == 18 && st.faces == 4 + 12, "Extrudar arestas: 12 quadriláteros novos (%d faces)", st.faces);
    geometry_unref(gn_geo);
    int cube1 = gadd(t, GEO_NODE_MESH_CUBE, 0, 0);
    nodetree_link(t, cube1, 0, ex, 0);
    t->nodes[ex].prop[0] = 2;
    t->nodes[ex].in[4][0] = 1; // Individual
    bool r14 = GN_RUN(ex, 0);
    CHECK(r14 && st.verts == 8 + 24 && st.faces == 6 + 24 && gn_close(st.bmax[0], 1.5, 1e-6), "Extrudar faces uma a uma: 32 vértices, 30 faces (%d, %d)", st.verts,
          st.faces);
    geometry_unref(gn_geo);
    t->nodes[ex].in[4][0] = 0; // as one region: the whole closed cube moves out by the averaged normals
    bool r15 = GN_RUN(ex, 0);
    CHECK(r15 && st.verts == 8 && st.faces == 6, "Extrudar o cubo inteiro como região: nada novo, os vértices só se movem (%d, %d)", st.verts, st.faces);
    geometry_unref(gn_geo);
    int sp = gadd(t, GEO_NODE_SET_POSITION, 0, 0);
    nodetree_link(t, ex, 0, sp, 0);
    nodetree_link(t, ex, 1, sp, 1); // Selection = Top
    gvec(t, sp, 3, 0, 0, 10);
    nodetree_link(t, grid, 0, ex, 0);
    t->nodes[ex].in[4][0] = 1;
    bool r16 = GN_RUN(sp, 0);
    CHECK(r16 && st.verts == 9 + 16 && fabs(st.bmax[2] - 11) < 1e-6 && fabs(st.bmin[2]) < 1e-6,
          "o campo Topo do Extrudar seleciona as faces novas de cima (só elas sobem 10: z máximo %.2f)", st.bmax[2]);
    geometry_unref(gn_geo);
    // subdivision
    int sub = gadd(t, GEO_NODE_SUBDIVISION_SURFACE, 0, 0);
    nodetree_link(t, cube1, 0, sub, 0);
    bool r17 = GN_RUN(sub, 0);
    CHECK(r17 && st.verts == 26 && st.faces == 24 && st.bmax[0] < 0.5 && st.bmax[0] > 0.3, "Superfície de subdivisão: 26 vértices, 24 faces, mais redonda (x máx %.3f)",
          st.bmax[0]);
    geometry_unref(gn_geo);
    // boolean: two unit cubes half over each other
    int ca = gadd(t, GEO_NODE_MESH_CUBE, 0, 0), cb = gadd(t, GEO_NODE_MESH_CUBE, 0, 0), tb = gadd(t, GEO_NODE_TRANSFORM, 0, 0), bo = gadd(t, GEO_NODE_MESH_BOOLEAN, 0, 0);
    gvec(t, tb, 1, 0.5f, 0.25f, 0.25f); // off the other cube's planes (no coplanar faces)
    nodetree_link(t, cb, 0, tb, 0);
    nodetree_link(t, ca, 0, bo, 0);
    nodetree_link(t, tb, 0, bo, 1);
    double vol[3];
    for (int op = 0; op < 3; op++) {
        t->nodes[bo].prop[0] = op;
        bool rb = GN_RUN(bo, 0);
        vol[op] = rb ? st.volume : -1;
        geometry_unref(gn_geo);
    }
    CHECK(gn_close(vol[0], 0.28125, 1e-4) && gn_close(vol[1], 1.71875, 1e-4) && gn_close(vol[2], 0.71875, 1e-4),
          "Booleano de dois cubos: interseção 0,28125, união 1,71875, diferença 0,71875 (%.5f %.5f %.5f)",
          vol[0], vol[1], vol[2]);
    // switch of numbers as a field: index > 3 picks True (1) else False (0), stored
    int sw = gadd(t, GEO_NODE_SWITCH, 0, 0), idx = gadd(t, GEO_NODE_INDEX, 0, 0), gt = gadd(t, NODE_MATH, 0, 0), stv = gadd(t, GEO_NODE_STORE_ATTRIBUTE, 0, 0);
    t->nodes[gt].prop[0] = MATH_GREATER_THAN;
    t->nodes[gt].in[1][0] = 3;
    t->nodes[sw].in[2][0] = 7;
    snprintf(t->nodes[stv].image, sizeof t->nodes[stv].image, "dist");
    nodetree_link(t, idx, 0, gt, 0);
    nodetree_link(t, gt, 0, sw, 0);
    nodetree_link(t, sw, 0, stv, 2);
    nodetree_link(t, cube1, 0, stv, 0);
    bool r18 = GN_RUN(stv, 0);
    CHECK(r18 && gn_close(st.attr, 7.0 * 4 / 8, 1e-6), "Chave de números como campo: o índice > 3 escolhe Verdadeiro (média %.3f = 3,5)", st.attr);
    geometry_unref(gn_geo);
    // instance on points with rotation, then realize; a Distribute's points
    int pts = gadd(t, GEO_NODE_MESH_LINE, 0, 0), iop = gadd(t, GEO_NODE_INSTANCE_ON_POINTS, 0, 0), re = gadd(t, GEO_NODE_REALIZE_INSTANCES, 0, 0),
        inst = gadd(t, GEO_NODE_MESH_CUBE, 0, 0);
    t->nodes[pts].in[0][0] = 3;
    gvec(t, inst, 0, 2, 0.2f, 0.2f);
    gvec(t, iop, 3, 0, 0, 1.5707963f); // a quarter turn about Z: the long side along Y
    nodetree_link(t, pts, 0, iop, 0);
    nodetree_link(t, inst, 0, iop, 2);
    nodetree_link(t, iop, 0, re, 0);
    bool r19 = GN_RUN(iop, 0);
    bool inst_ok = r19 && gn_geo->inst && gn_geo->inst->count == 3 && !gn_geo->mesh;
    geometry_unref(gn_geo);
    bool r20 = GN_RUN(re, 0);
    CHECK(inst_ok && r20 && st.verts == 24 && fabs(st.bmax[1] - 1.0) < 1e-5 && fabs(st.bmax[0] - 0.1) < 1e-5 && fabs(st.bmax[2] - 2.1) < 1e-5,
          "Instanciar nos pontos (girado 90° em Z) e Realizar: 3 caixas em pé no eixo Y (y máx %.3f)", st.bmax[1]);
    geometry_unref(gn_geo);
    int dg = gadd(t, GEO_NODE_MESH_GRID, 0, 0), dp = gadd(t, GEO_NODE_DISTRIBUTE_POINTS, 0, 0);
    t->nodes[dp].in[2][0] = 200;
    nodetree_link(t, dg, 0, dp, 0);
    nodetree_link(t, dp, 0, go, 0);
    Geometry* d1 = gn_eval(&s, obj, mi, err, sizeof err);
    t->nodes[dp].in[3][0] = 7; // another seed
    Geometry* d2 = gn_eval(&s, obj, mi, err, sizeof err);
    uint32_t n1 = d1 && d1->points ? d1->points->count : 0, n2 = d2 && d2->points ? d2->points->count : 0;
    bool inside = n1 > 0;
    for (uint32_t i = 0; inside && i < n1; i++)
        inside = fabsf(d1->points->co[i].x) <= 0.5f && fabsf(d1->points->co[i].y) <= 0.5f && d1->points->co[i].z == 0.0f;
    vec3 nrm = v3(0, 0, 0);
    char nm[32];
    snprintf(nm, sizeof nm, ".gn%d_1", dp);
    const GeoAttr* na = d1 ? geometry_attr_find(d1, GEO_COMP_POINTS, nm) : NULL;
    if (na && na->count) nrm = ((vec3*)na->data)[0];
    bool differ = n1 && n2 && (n1 != n2 || v3_len(v3_sub(d1->points->co[0], d2->points->co[0])) > 1e-6f);
    CHECK(n1 > 140 && n1 < 260 && n2 > 140 && n2 < 260 && differ && inside && fabsf(nrm.z - 1.0f) < 1e-6f,
          "Distribuir pontos (densidade 200 num quadrado de 1 m²): %u e %u pontos, outros lugares com outra semente, todos na face, normal +Z", n1, n2);
    geometry_unref(d1), geometry_unref(d2);
    // a repeat zone with no iterations passes its geometry; the Iteration output counts the passes
    int g2 = gadd(t, GEO_NODE_MESH_GRID, 0, 0), ri = gadd(t, GEO_NODE_REPEAT_INPUT, 0, 0);
    int ro = geonode_after_add(t, ri);
    int jn = gadd(t, GEO_NODE_JOIN, 0, 0), tz = gadd(t, GEO_NODE_TRANSFORM, 0, 0), cz = gadd(t, NODE_COMBINE_XYZ, 0, 0);
    nodetree_link(t, g2, 0, ri, 1);
    nodetree_link(t, ri, 1, jn, 0);  // the geometry so far
    nodetree_link(t, g2, 0, tz, 0);  // and a new grid lifted by the iteration's number
    nodetree_link(t, ri, 0, cz, 2);
    nodetree_link(t, cz, 0, tz, 1);
    nodetree_link(t, tz, 0, jn, 0);
    nodetree_link(t, jn, 0, ro, 0);
    t->nodes[ri].in[0][0] = 0;
    bool r21 = GN_RUN(ro, 0);
    int zero_verts = st.verts;
    geometry_unref(gn_geo);
    t->nodes[ri].in[0][0] = 4;
    bool r22 = GN_RUN(ro, 0);
    CHECK(ro >= 0 && geonode_zone_partner(t, ro) == ri && r21 && zero_verts == 9 && r22 && st.verts == 9 * 5 && fabs(st.bmax[2] - 3) < 1e-6,
          "Zona de repetição: 0 voltas passa a grade; 4 voltas juntam grades nas alturas 0 a 3 da Iteração (%d vértices, z máx %.1f)", st.verts, st.bmax[2]);
    geometry_unref(gn_geo);
    mods_remove(&s, mi);

    // 3. The simulation zone: a cube lifted by 1 each frame (Delta Time 0 on the first), kept from frame to frame
    int ms;
    NodeTree* ts = gn_modifier(&s, obj, "Sim", &ms);
    int sgi = gn_find_node(ts, GEO_NODE_GROUP_INPUT), sgo = gn_find_node(ts, GEO_NODE_GROUP_OUTPUT);
    int si = gadd(ts, GEO_NODE_SIM_INPUT, -300, 0);
    int so = geonode_after_add(ts, si);
    int stz = gadd(ts, GEO_NODE_TRANSFORM, 0, 0), scz = gadd(ts, NODE_COMBINE_XYZ, 0, 0), sadd = gadd(ts, NODE_MATH, 0, 0);
    ts->nodes[sadd].prop[0] = MATH_ADD;
    ts->nodes[sadd].in[1][0] = 1.0f;
    nodetree_unlink_input(ts, sgo, 0);
    bool sl = so >= 0 && nodetree_link(ts, sgi, 0, si, 0) && nodetree_link(ts, si, 1, stz, 0) && nodetree_link(ts, si, 0, sadd, 0) &&
              nodetree_link(ts, sadd, 0, scz, 2) && nodetree_link(ts, scz, 0, stz, 1) && nodetree_link(ts, stz, 0, so, 1) && nodetree_link(ts, so, 0, sgo, 0);
    const Mesh* base = &s.meshes[s.objects[obj].mesh];
    float zb = base->co[0].z, z[6] = { 0 };
    int frames[6] = { 1, 2, 3, 2, 5, 0 };
    for (int k = 0; k < 6; k++) {
        s.frame_current = frames[k];
        scene_evaluate(&s, -1);
        const Mesh* d = object_eval_mesh(&s, &s.objects[obj]);
        z[k] = d && d->vert_count ? d->co[0].z - zb : -99.0f;
    }
    float dt = 1.0f / (s.fps > 0.0f ? s.fps : 24.0f);
    int zones = 0, cached = 0;
    zones = geonodes_sim_info(&s, &cached);
    CHECK(sl && fabsf(z[0] - 1.0f) < 1e-5f && fabsf(z[1] - (2.0f + dt)) < 1e-5f && fabsf(z[2] - (3.0f + 2 * dt)) < 1e-5f && fabsf(z[3] - z[1]) < 1e-6f &&
              fabsf(z[4] - (5.0f + 4 * dt)) < 1e-4f && fabsf(z[5]) < 1e-6f && zones == 1 && cached == 5,
          "Zona de simulação: sobe 1 + Delta Time por quadro (z %.4f %.4f %.4f; volta ao 2: %.4f; pula ao 5: %.4f; antes do início: %.4f), %d quadros guardados",
          z[0], z[1], z[2], z[3], z[4], z[5], cached);
    // the Simulation tab: one zone listed; its Clear caches starts from the first frame again
    int nt = sim_type_count(), found = -1;
    for (int k = 0; k < nt; k++)
        if (strcmp(sim_type_at(k)->id, "GEONODES") == 0) found = k;
    const SimType* gst = found >= 0 ? sim_type_at(found) : NULL;
    int listed = gst && gst->count ? gst->count(&s) : 0;
    sim_reset_all(&s);
    int after = geonodes_sim_info(&s, &cached);
    // Skip on: the state stays where it was
    ts->nodes[so].in[0][0] = 1.0f;
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    s.frame_current = 2;
    scene_evaluate(&s, -1);
    const Mesh* d = object_eval_mesh(&s, &s.objects[obj]);
    float zs = d && d->vert_count ? d->co[0].z - zb : -99.0f;
    CHECK(listed == 1 && after == 0 && fabsf(zs) < 1e-6f, "aba Simulação: a zona aparece (%d) e Limpar caches recomeça (%d); Pular deixa o estado como estava (z %.3f)",
          listed, after, zs);
    s.frame_current = 1;
    scene_clear(&s);
}

// --- M2e: the trees through the .blend --------------------------------------------------------------------------

#include "blend_export.h"
#include "blend_import.h"

// Each reference graph's object of a scene (named grNN_...) evaluated and compared with Blender's numbers; how many match.
static int gn_ref_compare(Scene* s, const char* stage) {
    char path[512], line[512], err[160];
    snprintf(path, sizeof path, "%s/tests/data/geonodes/geonodes_ref.txt", TLENDER_SOURCE_DIR);
    FILE* f = fopen(path, "r");
    int matched = 0;
    while (f && fgets(line, sizeof line, f)) {
        GnStats r;
        memset(&r, 0, sizeof r);
        if (line[0] == '#' || sscanf(line, "%47s %d %d %d %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf %lf", r.name, &r.verts, &r.edges, &r.faces, &r.bmin[0],
                                     &r.bmin[1], &r.bmin[2], &r.bmax[0], &r.bmax[1], &r.bmax[2], &r.cen[0], &r.cen[1], &r.cen[2], &r.area, &r.volume,
                                     &r.attr) != 16)
            continue;
        int obj = -1, mod = -1;
        for (int o = 0; o < s->object_count; o++)
            if (strcmp(s->objects[o].name, r.name) == 0) obj = o;
        if (obj >= 0) mod = mods_find(s, obj, MOD_GEOMETRY_NODES);
        Geometry* g = obj >= 0 && mod >= 0 && s->objects[obj].mesh >= 0 ? gn_eval(s, obj, mod, err, sizeof err) : NULL;
        GnStats m;
        memset(&m, 0, sizeof m);
        if (g) gn_stats(g, &m);
        geometry_unref(g);
        bool boolean = strncmp(r.name, "gr05", 4) == 0;
        bool ok = g && (boolean || (m.verts == r.verts && m.edges == r.edges && m.faces == r.faces));
        for (int k = 0; k < 3 && ok; k++)
            ok = fabs(m.bmin[k] - r.bmin[k]) < 1e-4 && fabs(m.bmax[k] - r.bmax[k]) < 1e-4 && (boolean || fabs(m.cen[k] - r.cen[k]) < 1e-4);
        ok = ok && gn_close(m.area, r.area, boolean ? 1e-3 : 1e-4) && gn_close(m.volume, r.volume, boolean ? 1e-3 : 1e-4) && fabs(m.attr - r.attr) < 1e-4;
        if (ok) matched++;
        else
            printf("    %s %s: objeto %d, modificador %d, %d/%d/%d área %.5f volume %.5f (Blender %d/%d/%d %.5f %.5f) %s\n", stage, r.name, obj, mod, m.verts,
                   m.edges, m.faces, m.area, m.volume, r.verts, r.edges, r.faces, r.area, r.volume, g ? "" : err);
    }
    if (f) fclose(f);
    return matched;
}

static void test_geonodes_m2e(void) {
    printf("M2e: ida e volta da árvore no .blend\n");
    static Scene s, back;
    char path[512], err[256] = "";
    // 1. Blender's file (tools/geonodes_ref.py): the 10 groups and their modifiers, evaluated as Blender evaluated them
    snprintf(path, sizeof path, "%s/tests/data/geonodes/geonodes_ref.blend", TLENDER_SOURCE_DIR);
    scene_init_empty(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    BlendImport imp;
    bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    char rep[1024];
    blend_import_report(&imp, rep, sizeof rep);
    CHECK(ok && imp.geo_groups == 11 && geogroup_count(&s) == 11, "importa o .blend do Blender 5.3: %d grupos de geometria (%s)", imp.geo_groups, err);
    CHECK(imp.geo_unsupported_nodes == 1 && strstr(imp.ignored_types, "GeometryNodeMeshToPoints") && strstr(rep, "GeometryNodeMeshToPoints"),
          "o node sem equivalente fica de fora e aparece no relatório: \"%s\"", rep);
    int m1 = gn_ref_compare(&s, "importado");
    CHECK(m1 == 10, "os 10 grafos importados dão o mesmo resultado do Blender (%d de 10)", m1);
    int g10 = geogroup_find(&s, "gr10_repeat");
    const NodeTree* rt = g10 >= 0 ? s.geo_groups->items[g10].tree : NULL;
    int ri = gn_find_node(rt, GEO_NODE_REPEAT_INPUT), ro = gn_find_node(rt, GEO_NODE_REPEAT_OUTPUT);
    CHECK(ri >= 0 && ro >= 0 && geonode_zone_partner(rt, ri) == ro, "a zona de repetição volta pareada (pelo output_node_id do Blender)");
    // 2. Exported by Tlender (Blender 5.3) and read back: the same groups, nodes and results
    blend_import_free(&imp);
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    eo.target_version = 503;
    BlendExportReport er;
    memset(&er, 0, sizeof er);
    const char* out = "tlender_test_geonodes_export.blend";
    bool ex = blend_export_file(&s, out, &eo, &er, err, sizeof err);
    CHECK(ex, "exporta para o Blender 5.3 (%s) %s", err, er.warnings);
    scene_init_empty(&back);
    ok = ex && blend_import_file(&back, out, &opt, &imp, err, sizeof err);
    int same_nodes = 0;
    for (int i = 0; i < geogroup_count(&s); i++) {
        int j = geogroup_find(&back, s.geo_groups->items[i].name);
        if (j >= 0 && back.geo_groups->items[j].tree->node_count == s.geo_groups->items[i].tree->node_count &&
            back.geo_groups->items[j].tree->link_count == s.geo_groups->items[i].tree->link_count)
            same_nodes++;
    }
    CHECK(ok && geogroup_count(&back) == 11 && same_nodes == 11 && imp.geo_unsupported_nodes == 0,
          "relido: os 11 grupos com os mesmos nodes e ligações (%d de 11; %s)", same_nodes, err);
    int m2 = ok ? gn_ref_compare(&back, "ida e volta") : 0;
    CHECK(m2 == 10, "os 10 grafos depois de exportar e importar de novo dão o mesmo resultado do Blender (%d de 10)", m2);
    if (ok) blend_import_free(&imp);
    // 3. A Tlender-only node (the Wrangle) is left out of the file with a warning
    int wm;
    int obj = scene_add_primitive(&back, PRIM_CUBE, v3(0, 0, 0));
    NodeTree* wt = gn_modifier(&back, obj, "SoTlender", &wm);
    int wr = nodetree_add_node(wt, GEO_NODE_WRANGLE, 0, 0);
    snprintf(wt->nodes[wr].image, sizeof wt->nodes[wr].image, "@P.z += 1");
    memset(&er, 0, sizeof er);
    ex = blend_export_file(&back, "tlender_test_geonodes_export2.blend", &eo, &er, err, sizeof err);
    CHECK(ex && strstr(er.warnings, "Wrangle") != NULL, "o Wrangle (só do Tlender) fica de fora com aviso: \"%s\"", er.warnings);
    remove("tlender_test_geonodes_export2.blend");
    scene_clear(&back);
    scene_clear(&s);
}

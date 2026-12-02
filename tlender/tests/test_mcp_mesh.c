// MCP tests of the mesh tools (tlender_tests mcp-mesh). Included by test_core.c after test_mcp.c.
#include "mcp_mesh.h"
#include "mcp_tool_util.h"
#include "mesh_undo.h"
#include "sculpt.h"
#include "shapekey.h"

// A cube of side 2: the 8 corners and 6 quads, wound outward.
static const float k_mcp_cube_co[24] = { -1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1, -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1 };
static const uint32_t k_mcp_cube_sizes[6] = { 4, 4, 4, 4, 4, 4 };
static const uint32_t k_mcp_cube_loops[24] = { 0, 3, 2, 1, 4, 5, 6, 7, 0, 1, 5, 4, 1, 2, 6, 5, 2, 3, 7, 6, 3, 0, 4, 7 };

static McpMeshInput mcp_t_cube_input(void) {
    McpMeshInput in;
    memset(&in, 0, sizeof in);
    in.co = k_mcp_cube_co;
    in.vert_count = 8;
    in.face_size = k_mcp_cube_sizes;
    in.face_count = 6;
    in.loops = k_mcp_cube_loops;
    in.loop_count = 24;
    return in;
}

// The input is refused with that problem, and the message has the words that say what and how to fix it.
static void mcp_t_refused(const char* what, const McpMeshInput* in, McpMeshProblem p, uint32_t where, const char* words) {
    McpMeshReport r;
    bool ok = mcp_mesh_validate(in, &r);
    CHECK(!ok && r.problem == (int)p && r.where == where && strstr(r.message, words), "%s: problema %d em %u, \"%s\"", what, r.problem, r.where,
          r.message);
}

static void test_mcp_mesh_validate(void) {
    printf("MCP malha: o que a IA manda é conferido antes de entrar na cena\n");
    McpMeshInput in = mcp_t_cube_input();
    McpMeshReport r;
    CHECK(mcp_mesh_validate(&in, &r) && r.problem == MCP_MESH_OK && !r.degenerate_faces && !r.nonmanifold_edges && !r.flipped_edges && !r.loose_verts,
          "cubo válido, sem avisos: %s", r.message);
    uint32_t loops[28], sizes[7];
    memcpy(loops, k_mcp_cube_loops, sizeof k_mcp_cube_loops);
    memcpy(sizes, k_mcp_cube_sizes, sizeof k_mcp_cube_sizes);
    in.loops = loops;
    in.face_size = sizes;
    loops[9] = 8;
    mcp_t_refused("índice 8 de 8", &in, MCP_MESH_BAD_INDEX, 2, "faces[2][1] is vertex 8, the mesh has 8 vertices (0..7)");
    loops[9] = 0;
    mcp_t_refused("vértice repetido", &in, MCP_MESH_REPEATED_VERTEX, 2, "repeats vertex 0");
    memcpy(loops, k_mcp_cube_loops, sizeof k_mcp_cube_loops);
    sizes[5] = 2;
    in.loop_count = 22;
    mcp_t_refused("face de 2", &in, MCP_MESH_FACE_TOO_SMALL, 5, "at least 3");
    sizes[5] = 4;
    in.loop_count = 23;
    mcp_t_refused("cantos a menos", &in, MCP_MESH_LOOP_COUNT, 5, "must match");
    in.loop_count = 28;
    mcp_t_refused("cantos a mais", &in, MCP_MESH_LOOP_COUNT, 0, "must match");
    sizes[6] = 4;
    loops[24] = 1;
    loops[25] = 2;
    loops[26] = 3;
    loops[27] = 0; // faces[0] walked the other way
    in.face_count = 7;
    mcp_t_refused("face duplicada", &in, MCP_MESH_DUPLICATE_FACE, 6, "same vertices as faces[0]");
    in = mcp_t_cube_input();
    float co[24];
    memcpy(co, k_mcp_cube_co, sizeof co);
    in.co = co;
    co[7] = NAN;
    mcp_t_refused("NaN", &in, MCP_MESH_NOT_FINITE, 2, "finite");
    co[7] = 1e7f;
    mcp_t_refused("1e7", &in, MCP_MESH_NOT_FINITE, 2, "finite");
    in = mcp_t_cube_input();
    float uv[48] = { 0 };
    uv[11] = INFINITY;
    in.uv = uv;
    mcp_t_refused("UV infinito", &in, MCP_MESH_NOT_FINITE, 5, "UV");
    in = mcp_t_cube_input();
    uint32_t edges[2] = { 3, 3 };
    in.edges = edges;
    in.edge_count = 1;
    mcp_t_refused("aresta num vértice só", &in, MCP_MESH_BAD_EDGE, 0, "both ends");
    edges[1] = 20;
    mcp_t_refused("aresta fora", &in, MCP_MESH_BAD_INDEX, 0, "(0..7)");
    in = mcp_t_cube_input();
    uint16_t mats[6] = { 0, 0, 0, 200, 0, 0 };
    in.face_mat = mats;
    mcp_t_refused("slot 200", &in, MCP_MESH_BAD_SLOT, 3, "slot 200");
    in = mcp_t_cube_input();
    in.vert_count = MCP_MESH_MAX_VERTS + 1;
    mcp_t_refused("grande demais", &in, MCP_MESH_TOO_BIG, 0, "too big");
    // warnings: the mesh is made as given
    static const float wco[] = { 0, 0, 0, 1, 0, 0, 1, 1, 0, 0, 1, 0, 2, 0, 0, 2, 1, 0, 3, 0, 0, 9, 9, 9 };
    static const uint32_t wsizes[] = { 4, 4, 3 };
    static const uint32_t wloops[] = { 0, 1, 2, 3, /* wound against it */ 1, 2, 5, 4, /* on a line */ 0, 4, 6 };
    memset(&in, 0, sizeof in);
    in.co = wco;
    in.vert_count = 8;
    in.face_size = wsizes;
    in.face_count = 3;
    in.loops = wloops;
    in.loop_count = 11;
    CHECK(mcp_mesh_validate(&in, &r) && r.degenerate_faces == 1 && r.first_degenerate[0] == 2 && r.flipped_edges == 1 && r.first_flipped_face[0] == 1 &&
              r.loose_verts == 1 && !r.nonmanifold_edges,
          "avisos: %u degeneradas, %u arestas invertidas (face %u), %u soltos", r.degenerate_faces, r.flipped_edges, r.first_flipped_face[0],
          r.loose_verts);
}

// A flat grid of side x side vertices as an input (arrays malloc'd, freed by the caller).
static McpMeshInput mcp_t_grid_input(uint32_t side, float** co, uint32_t** sizes, uint32_t** loops) {
    McpMeshInput in;
    memset(&in, 0, sizeof in);
    uint32_t nv = side * side, nf = (side - 1) * (side - 1);
    *co = malloc(sizeof(float) * 3 * nv);
    *sizes = malloc(sizeof(uint32_t) * nf);
    *loops = malloc(sizeof(uint32_t) * 4 * nf);
    for (uint32_t i = 0; i < nv; i++) {
        (*co)[3 * i] = (float)(i % side) * 0.01f;
        (*co)[3 * i + 1] = (float)(i / side) * 0.01f;
        (*co)[3 * i + 2] = 0.0f;
    }
    uint32_t f = 0;
    for (uint32_t y = 0; y + 1 < side; y++)
        for (uint32_t x = 0; x + 1 < side; x++, f++) {
            uint32_t a = y * side + x;
            uint32_t* l = *loops + 4 * f;
            l[0] = a, l[1] = a + 1, l[2] = a + side + 1, l[3] = a + side;
            (*sizes)[f] = 4;
        }
    in.co = *co;
    in.vert_count = nv;
    in.face_size = *sizes;
    in.face_count = nf;
    in.loops = *loops;
    in.loop_count = 4 * nf;
    return in;
}

static void test_mcp_mesh_core(void) {
    printf("MCP malha: montar com uma reconstrução, conferir, topo e seleção\n");
    static Scene s;
    scene_init_empty(&s);
    McpMeshInput in = mcp_t_cube_input();
    // loose edges: a face edge and a repeated pair are skipped
    static const float co[27] = { -1, -1, -1, 1, -1, -1, 1, 1, -1, -1, 1, -1, -1, -1, 1, 1, -1, 1, 1, 1, 1, -1, 1, 1, 3, 3, 3 };
    static const uint32_t edges[] = { 0, 1, 8, 6, 6, 8 };
    uint8_t smooth[6] = { 1, 0, 0, 0, 0, 0 };
    uint16_t mats[6] = { 0, 1, 0, 0, 0, 0 };
    in.co = co;
    in.vert_count = 9;
    in.edges = edges;
    in.edge_count = 3;
    in.smooth = smooth;
    in.face_mat = mats;
    McpMeshReport r;
    CHECK(mcp_mesh_validate(&in, &r), "cubo com arestas soltas: %s", r.message);
    int mi = scene_alloc_mesh(&s);
    CHECK(mi >= 0, "slot");
    if (mi < 0) return;
    Mesh* m = &s.meshes[mi];
    uint32_t before = g_mesh_rebuild_count;
    bool built = mcp_mesh_build(m, &in);
    m->refcount = 1;
    CHECK(built && g_mesh_rebuild_count == before + 1, "montado com 1 reconstrução (%u)", g_mesh_rebuild_count - before);
    CHECK(m->vert_count == 9 && m->face_count == 6 && m->loop_count == 24 && m->edge_count == 12 && m->loose_count == 1 && mesh_face_smooth(m, 0) &&
              !mesh_face_smooth(m, 1) && m->face_mat[1] == 1 && !mesh_has_uv(m) && m->bmax.x == 3.0f,
          "8/12/6, uma aresta solta, liso e slot guardados, sem UV (%u soltas)", m->loose_count);
    char why[200] = "";
    CHECK(mcp_mesh_check(m, why, sizeof why), "íntegra: %s", why);
    // corrupted by hand: caught
    uint32_t keep = m->loops[5];
    m->loops[5] = 99;
    CHECK(!mcp_mesh_check(m, why, sizeof why) && strstr(why, "corner 5"), "canto fora: %s", why);
    m->loops[5] = keep;
    keep = m->face_start[2];
    m->face_start[2] = 7;
    CHECK(!mcp_mesh_check(m, why, sizeof why) && strstr(why, "face 2"), "face fora de lugar: %s", why);
    m->face_start[2] = keep;
    m->face_size[1] = 2;
    CHECK(!mcp_mesh_check(m, why, sizeof why), "face de 2: %s", why);
    m->face_size[1] = 4;
    m->co[3].y = NAN;
    CHECK(!mcp_mesh_check(m, why, sizeof why) && strstr(why, "vertex 3"), "NaN: %s", why);
    m->co[3].y = 1;
    keep = m->vert_count;
    m->vert_count = m->vert_cap + 1;
    CHECK(!mcp_mesh_check(m, why, sizeof why), "contagem acima da capacidade: %s", why);
    m->vert_count = keep;
    CHECK(mcp_mesh_check(m, why, sizeof why), "de volta: %s", why);
    // selection: on the vertices
    uint32_t two[2] = { 0, 1 }, extra[8];
    mcp_mesh_select_faces(m, two, 2, MCP_SEL_SET);
    CHECK(mesh_selected_vert_count(m) == 8 && mcp_mesh_implied_faces(m, two, 2, extra, 8) == 4 && extra[0] == 2,
          "faces 0 e 1 do cubo selecionam as outras 4");
    mcp_mesh_select_faces(m, two, 1, MCP_SEL_SET);
    CHECK(mesh_selected_face_count(m) == 1 && mcp_mesh_implied_faces(m, two, 1, extra, 8) == 0, "uma face só");
    mcp_mesh_select_verts(m, two, 1, MCP_SEL_REMOVE);
    CHECK(mesh_selected_vert_count(m) == 3, "tirar um vértice");
    uint32_t e0 = 12; // the loose edge
    mcp_mesh_select_edges(m, &e0, 1, MCP_SEL_SET);
    JsonWriter w;
    jw_init(&w);
    jw_obj_begin(&w);
    mcp_jw_selected(&w, m);
    jw_obj_end(&w);
    CHECK(mesh_selected_vert_count(m) == 2 && w.buf && strstr(w.buf, "\"selected\":{\"verts\":[6,8],\"faces\":[]}"), "aresta solta: %s", w.buf);
    jw_free(&w);
    // what an operator kept
    McpMeshKeep k;
    bool vk = false, fk = false;
    CHECK(mcp_mesh_keep_take(m, &k), "cópia");
    mcp_mesh_keep_compare(&k, m, &vk, &fk);
    bool same = vk && fk;
    m->co[2].x += 1.0f;
    mcp_mesh_keep_compare(&k, m, &vk, &fk);
    CHECK(same && !vk && fk, "mover um vértice: os índices dos vértices deixam de valer, os das faces valem");
    mcp_mesh_keep_free(&k);
    // 100 000 vertices
    float* gco;
    uint32_t *gs, *gl;
    McpMeshInput g = mcp_t_grid_input(317, &gco, &gs, &gl);
    int gi = scene_alloc_mesh(&s);
    double t0 = tl_time_seconds();
    bool ok = gi >= 0 && mcp_mesh_validate(&g, &r);
    before = g_mesh_rebuild_count;
    ok = ok && mcp_mesh_build(&s.meshes[gi], &g);
    double dt = tl_time_seconds() - t0;
    printf("    (%u vértices validados e montados em %.3f s)\n", g.vert_count, dt);
    CHECK(ok && g_mesh_rebuild_count == before + 1 && dt < 1.0 && mcp_mesh_check(&s.meshes[gi], why, sizeof why), "100 mil em menos de 1 s: %.3f", dt);
    if (gi >= 0) s.meshes[gi].refcount = 1;
    free(gco);
    free(gs);
    free(gl);
    scene_clear(&s);
}

// The answer as JSON (false: not JSON). json_free after.
static bool mcp_t_json(const char* text, JsonDoc* d) {
    char err[200];
    return text && json_parse(text, strlen(text), d, err, sizeof err);
}

// The call is refused with an error that has these words, and nothing changes: no undo step, no object, no rebuild.
static void mcp_t_call_refused(McpHost* h, const char* tool, const char* args, const char* words) {
    bool e = false;
    int undos = g_mcp_undos;
    uint32_t rebuilds = g_mesh_rebuild_count;
    int objects = h->scene->object_count;
    char* t = mcp_t_tool_big(h, tool, args, &e);
    CHECK(e && strstr(t, words) && g_mcp_undos == undos && g_mesh_rebuild_count == rebuilds && h->scene->object_count == objects,
          "%s %.120s: recusada com \"%s\": %.300s", tool, args, words, t);
    free(t);
}

// A cube object named "Cubo"; its index.
static int mcp_t_cube_object(McpHost* h) {
    bool e = false;
    free(mcp_t_tool(h, "create_object", "{\"type\":\"cube\",\"name\":\"Cubo\"}", &e));
    return mcp_t_find(h->scene, "Cubo");
}

static void test_mcp_get_mesh(void) {
    printf("MCP: get_mesh\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_cube_object(&h);
    CHECK(obj >= 0, "o cubo");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    h.access = MCP_ACCESS_READ; // reading stays in the read only access
    g_mcp_undos = 0;
    bool e = false;
    char* t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Cubo\"}", &e);
    char want[100];
    snprintf(want, sizeof want, "\"topo\":%u", (unsigned)m->topo_stamp);
    CHECK(!e && strstr(t, "\"total\":{\"v\":8,\"e\":12,\"f\":6,\"loops\":24}") && strstr(t, want) &&
              strstr(t, "\"bounds\":{\"min\":[-1,-1,-1],\"max\":[1,1,1]}"),
          "resumo: 8/12/6: %s", t);
    free(t);
    // pages of 3 join to the whole, next null at the end
    int start = 0, pages = 0, got = 0;
    bool same = true;
    while (start >= 0 && pages < 10) {
        char args[160];
        snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"what\":\"verts\",\"start\":%d,\"count\":3}", start);
        t = mcp_t_tool(&h, "get_mesh", args, &e);
        JsonDoc d;
        start = -1;
        if (!e && mcp_t_json(t, &d)) {
            const JsonValue* co = json_get(&d.root, "co");
            for (size_t i = 0; i + 2 < json_len(co); i += 3, got++)
                same &= got < 8 && fabsf((float)json_num(json_at(co, i), 9) - m->co[got].x) < 1e-5f &&
                        fabsf((float)json_num(json_at(co, i + 2), 9) - m->co[got].z) < 1e-5f;
            const JsonValue* next = json_get(&d.root, "next");
            if (next && next->type == JSON_NUMBER) start = (int)next->num;
            json_free(&d);
        }
        pages++;
        free(t);
    }
    CHECK(pages == 3 && got == 8 && same, "3 paginas, 8 vertices iguais (%d paginas, %d)", pages, got);
    t = mcp_t_tool(&h, "get_mesh",
                   "{\"object\":\"Cubo\",\"what\":\"faces\",\"fields\":[\"verts\",\"normal\",\"center\",\"material\",\"uv\",\"smooth\"],\"count\":1}", &e);
    CHECK(!e && strstr(t, "\"verts\":[[") && strstr(t, "\"uv\":[[") && strstr(t, "\"material\":[0]") && strstr(t, "\"next\":1") &&
              strstr(t, "\"smooth\":[]"),
          "faces com os campos: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"edges\",\"fields\":[\"verts\",\"sharp\",\"crease\"],\"start\":10}", &e);
    CHECK(!e && strstr(t, "\"count\":2") && strstr(t, "\"next\":null") && strstr(t, "\"sharp\":[]") && strstr(t, "\"crease\":[]"), "arestas: %s", t);
    free(t);
    s.objects[obj].loc = v3(10, 0, 0);
    s.objects[obj].scale = v3(2, 2, 2);
    t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Cubo\",\"space\":\"world\"}", &e);
    CHECK(!e && strstr(t, "\"min\":[8,-2,-2],\"max\":[12,2,2]"), "espaco do mundo: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"fields\":[\"normal\",\"sel\"],\"count\":1}", &e);
    CHECK(!e && strstr(t, "0.57735") && strstr(t, "\"sel\":[0]"), "normal do vertice e selecao: %s", t);
    free(t);
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"count\":60000}", "from 1 to 50000");
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"start\":9}", "from 0 to 8");
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"verts\",\"fields\":[\"uv\"]}", "unknown field");
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"cantos\"}", "summary, verts");
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Nada\"}", "list_objects");
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"topo\":1}", "call get_mesh again");
    uint32_t keep = m->loops[3];
    m->loops[3] = 1000;
    mcp_t_call_refused(&h, "get_mesh", "{\"object\":\"Cubo\",\"what\":\"faces\"}", "corrupted (corner 3 is vertex 1000, the mesh has 8 vertices): take back");
    m->loops[3] = keep;
    scene_add_camera(&s, v3(0, 0, 5), v3(0, 0, 0));
    char args[200];
    snprintf(args, sizeof args, "{\"object\":\"%s\"}", s.objects[s.object_count - 1].name);
    mcp_t_call_refused(&h, "get_mesh", args, "not a mesh object");
    CHECK(g_mcp_undos == 0, "ler nao cria passo de desfazer");
    // a page of 50 000 vertices
    float* gco;
    uint32_t *gs, *gl;
    McpMeshInput g = mcp_t_grid_input(224, &gco, &gs, &gl);
    int gi = scene_alloc_mesh(&s);
    Object* o = gi >= 0 && mcp_mesh_build(&s.meshes[gi], &g) ? scene_new_object(&s, OBJ_MESH, "Grande", v3(0, 0, 0)) : NULL;
    CHECK(o != NULL, "a malha grande");
    if (o) {
        o->mesh = gi;
        s.meshes[gi].refcount = 1;
        double t0 = tl_time_seconds();
        t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Grande\",\"what\":\"verts\",\"count\":50000}", &e);
        double dt = tl_time_seconds() - t0;
        printf("    (get_mesh: pagina de 50000 vertices, %zu bytes, em %.3f s)\n", strlen(t), dt);
        CHECK(!e && strstr(t, "\"next\":50000") && dt < 0.3, "pagina de 50 mil em menos de 0,3 s: %.3f", dt);
        free(t);
    }
    free(gco);
    free(gs);
    free(gl);
    scene_clear(&s);
}

// One state of the scene as the program's undo keeps it (app.c undo_capture): the objects and a MeshSnap of each mesh.
// Restoring one brings back what a call made (redo) or takes it away (undo).
typedef struct McpTState {
    int object_count;
    Object* objects;
    int mesh_cap;
    MeshSnap** meshes;
} McpTState;

static McpTState mcp_t_state(const Scene* s) {
    McpTState u = { s->object_count, malloc(sizeof(Object) * (size_t)(s->object_count + 1)), s->mesh_cap, NULL };
    memcpy(u.objects, s->objects, sizeof(Object) * (size_t)s->object_count);
    u.meshes = calloc((size_t)s->mesh_cap + 1, sizeof *u.meshes);
    for (int i = 0; i < s->mesh_cap; i++)
        if (s->meshes[i].used) u.meshes[i] = mesh_snap_capture(&s->meshes[i], NULL);
    return u;
}

static void mcp_t_state_restore(Scene* s, const McpTState* u) {
    s->object_count = u->object_count;
    memcpy(s->objects, u->objects, sizeof(Object) * (size_t)u->object_count);
    for (int i = 0; i < s->mesh_cap; i++) {
        bool want = i < u->mesh_cap && u->meshes[i];
        if (!want && s->meshes[i].used) mesh_free(&s->meshes[i]);
        if (!want) continue;
        if (!s->meshes[i].used) {
            mesh_reset(&s->meshes[i]);
            s->meshes[i].refcount = 1;
        }
        CHECK(mesh_snap_restore(&s->meshes[i], u->meshes[i]) >= 0, "restaurar a malha %d", i);
    }
}

static void mcp_t_state_free(McpTState* u) {
    for (int i = 0; i < u->mesh_cap; i++) mesh_snap_free(u->meshes[i]);
    free(u->meshes);
    free(u->objects);
}

// The editable data of a mesh as one number (positions, faces, UVs, flags, edges, materials).
static uint64_t mcp_t_mesh_hash(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
#define MIX(p, bytes)                                                                       \
    for (size_t k_ = 0; (p) && k_ < (size_t)(bytes); k_++)                                  \
        h = (h ^ ((const uint8_t*)(p))[k_]) * 1099511628211ull
    MIX(m->co, sizeof *m->co * m->vert_count);
    MIX(m->vsel, sizeof *m->vsel * m->vert_count);
    MIX(m->loops, sizeof *m->loops * m->loop_count);
    MIX(m->face_size, sizeof *m->face_size * m->face_count);
    MIX(m->uv, sizeof *m->uv * m->loop_count);
    MIX(m->face_mat, sizeof *m->face_mat * m->face_count);
    MIX(m->fflag, m->face_count);
    MIX(m->eflag, m->edge_count);
    for (uint32_t e = 0; e < m->edge_count; e++) {
        float v[2] = { mesh_edge_crease(m, e), mesh_edge_bweight(m, e) };
        MIX(v, sizeof v);
    }
    MIX(m->loose, sizeof *m->loose * m->loose_count);
#undef MIX
    uint32_t extra[4] = { m->vert_count, m->face_count, (uint32_t)m->no_uv, (uint32_t)m->auto_smooth };
    return h ^ (((uint64_t)extra[0] << 40) + ((uint64_t)extra[1] << 20) + extra[2] * 2u + extra[3]);
}

// A house: 8 vertices and 7 faces (open under the roof: two slopes), one UV per corner.
#define MCP_T_HOUSE_VERTS "[-1,-1,0, 1,-1,0, 1,1,0, -1,1,0, -1,-1,1, 1,-1,1, 1,1,1, -1,1,1, 0,-1,1.8, 0,1,1.8]"
#define MCP_T_HOUSE_FACES "[[0,3,2,1],[0,1,5,8,4],[2,3,7,9,6],[1,2,6,5],[3,0,4,7],[5,6,9,8],[8,9,7,4]]"

static void test_mcp_create_mesh(void) {
    printf("MCP: create_mesh\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_READ);
    bool e = false;
    char* t = mcp_t_tool(&h, "create_mesh", "{\"verts\":" MCP_T_HOUSE_VERTS ",\"faces\":" MCP_T_HOUSE_FACES "}", &e);
    CHECK(e && strstr(t, "read only") && s.object_count == 0, "so ler: recusada: %s", t);
    free(t);
    int st = 0;
    char* list = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/list\"}", &st);
    CHECK(list && strstr(list, "\"get_mesh\"") && !strstr(list, "\"create_mesh\"") && !strstr(list, "\"set_mesh_"), "tools/list so leitura");
    free(list);
    h.access = MCP_ACCESS_EDIT;
    g_mcp_undos = 0;
    McpTState before = mcp_t_state(&s);
    uint32_t rebuilds = g_mesh_rebuild_count;
    t = mcp_t_tool(&h, "create_mesh",
                   "{\"name\":\"Casa\",\"verts\":" MCP_T_HOUSE_VERTS ",\"faces\":" MCP_T_HOUSE_FACES
                   ",\"smooth\":[5,6],\"materials\":[0,0,0,0,0,1,1],\"location\":[1,2,3],\"rotation\":[0,0,90],\"scale\":2,\"collection\":\"Vila\"}",
                   &e);
    int obj = mcp_t_find(&s, "Casa");
    CHECK(!e && obj >= 0 && strstr(t, "\"object\":\"Casa\"") && strstr(t, "\"total\":{\"v\":10,\"e\":15,\"f\":7,\"loops\":30}") && !strstr(t, "warnings"),
          "a casa: %s", t);
    free(t);
    if (obj < 0) {
        mcp_t_state_free(&before);
        scene_clear(&s);
        return;
    }
    const Object* o = &s.objects[obj];
    Mesh* m = &s.meshes[o->mesh];
    CHECK(g_mcp_undos == 1 && g_mesh_rebuild_count == rebuilds + 1, "1 passo (%d) e 1 reconstrucao (%u)", g_mcp_undos, g_mesh_rebuild_count - rebuilds);
    CHECK(o->loc.x == 1 && o->loc.z == 3 && fabsf(o->rot.z - TL_PI * 0.5f) < 1e-5f && o->scale.y == 2 && o->slot_count == 2 && o->mat_slots[0] == -1 &&
              mesh_face_smooth(m, 6) && !mesh_face_smooth(m, 0) && m->face_mat[6] == 1 && !mesh_has_uv(m) && s.active == obj &&
              scene_coll_find(&s, "Vila") >= 0 && m->refcount == 1,
          "lugar, slots, liso, selecao e colecao");
    // get_mesh gives back what was sent
    t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Casa\",\"what\":\"faces\"}", &e);
    CHECK(!e && strstr(t, "\"verts\":" MCP_T_HOUSE_FACES), "as mesmas faces: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Casa\",\"what\":\"verts\"}", &e);
    CHECK(!e && strstr(t, "\"co\":[-1,-1,0,1,-1,0,1,1,0,-1,1,0,-1,-1,1,1,-1,1,1,1,1,-1,1,1,0,-1,1.8,0,1,1.8]"), "os mesmos vertices: %s", t);
    free(t);
    // undo and redo as the program's: gone and back, the same data
    uint64_t hash = mcp_t_mesh_hash(m);
    int mi = o->mesh;
    McpTState after = mcp_t_state(&s);
    mcp_t_state_restore(&s, &before);
    CHECK(s.object_count == 0 && !s.meshes[mi].used, "desfazer tira o objeto e a malha");
    mcp_t_state_restore(&s, &after);
    char why[200] = "";
    CHECK(s.object_count == after.object_count && s.meshes[mi].used && mcp_mesh_check(&s.meshes[mi], why, sizeof why) &&
              mcp_t_mesh_hash(&s.meshes[mi]) == hash,
          "refazer traz a mesma malha %s", why);
    mcp_t_state_free(&before);
    mcp_t_state_free(&after);
    // UVs, loose edges, a material, the flat form of the faces and warnings
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Telha\"}", &e));
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "create_mesh",
                   "{\"name\":\"Quadro\",\"verts\":[0,0,0, 1,0,0, 1,1,0, 0,1,0, 2,2,2, 3,3,3],\"faces\":{\"sizes\":[4],\"idx\":[0,1,2,3]},"
                   "\"uv\":[0,0, 1,0, 1,1, 0,0.5],\"edges\":[3,4, 0,1],\"material\":\"Telha\"}",
                   &e);
    int q = mcp_t_find(&s, "Quadro");
    CHECK(!e && q >= 0 && strstr(t, "\"warnings\":{\"loose_verts\":1}") && g_mcp_undos == 1, "avisos: %s", t);
    free(t);
    if (q >= 0) {
        Mesh* qm = &s.meshes[s.objects[q].mesh];
        CHECK(mesh_has_uv(qm) && qm->uv[3][1] == 0.5f && qm->loose_count == 1 && s.objects[q].slot_count == 1 &&
                  s.objects[q].mat_slots[0] == mcp_find_material(&s, "Telha"),
              "UV, aresta solta (a que ja era da face fica fora) e material");
    }
    // every refusal: no object, no mesh slot, no step
    int used = 0, used_after = 0;
    for (int i = 0; i < s.mesh_cap; i++) used += s.meshes[i].used;
    mcp_t_call_refused(&h, "create_mesh", "{}", "\"verts\" is required");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[]}", "is empty");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0]}", "3 per element");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,\"a\",0]}", "verts[4] is not a number");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1e7,0,0]}", "over 1e6");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,3]]}", "faces[0][2] is vertex 3, the mesh has 3 vertices (0..2)");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1]]}", "at least 3");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,-1]]}", "faces[0][2] is not a vertex index");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,1]]}", "repeats vertex 1");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,2],[2,1,0]]}", "same vertices as faces[0]");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":{\"sizes\":[3],\"idx\":[0,1]}}", "must match");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,2]],\"uv\":[0,0,1,1]}", "has 2 corners, the faces have 3");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0],\"edges\":[0]}", "two per loose edge");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0],\"edges\":[1,1]}", "both ends on vertex 1");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0],\"edges\":[0,2]}", "from 0 to 1");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,2]],\"materials\":[200]}", "from 0 to 127");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,2]],\"smooth\":[1]}", "from 0 to 0");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0],\"material\":\"Nenhum\"}", "create_material");
    mcp_t_call_refused(&h, "create_mesh", "{\"verts\":[0,0,0],\"location\":[0,0]}", "\"location\" is [x,y,z]");
    for (int i = 0; i < s.mesh_cap; i++) used_after += s.meshes[i].used;
    CHECK(used == used_after, "nenhum slot de malha ficou ocupado (%d e %d)", used, used_after);
    scene_clear(&s);
}

// "[x,y,z,...]" and "[[a,b,c,d],...]" of a surface of nu x nv quads written into a heap text after prefix. wrap: both
// directions close on themselves (a torus: a tyre). point gives the vertex (i, k).
static char* mcp_t_surface_args(const char* prefix, uint32_t nu, uint32_t nv, bool wrap, vec3 (*point)(uint32_t, uint32_t, uint32_t, uint32_t)) {
    uint32_t cu = wrap ? nu : nu + 1, cv = wrap ? nv : nv + 1;
    size_t cap = strlen(prefix) + (size_t)cu * cv * 40 + (size_t)nu * nv * 40 + 64, len = 0;
    char* a = malloc(cap);
    if (!a) return NULL;
    len += (size_t)snprintf(a + len, cap - len, "{%s\"verts\":[", prefix);
    for (uint32_t k = 0; k < cv; k++)
        for (uint32_t i = 0; i < cu; i++) {
            vec3 p = point(i, k, nu, nv);
            len += (size_t)snprintf(a + len, cap - len, "%s%.6g,%.6g,%.6g", i + k ? "," : "", p.x, p.y, p.z);
        }
    len += (size_t)snprintf(a + len, cap - len, "],\"faces\":[");
    for (uint32_t k = 0; k < nv; k++)
        for (uint32_t i = 0; i < nu; i++) {
            uint32_t i1 = (i + 1) % cu, k1 = (k + 1) % cv;
            len += (size_t)snprintf(a + len, cap - len, "%s[%u,%u,%u,%u]", i + k ? "," : "", k * cu + i, k * cu + i1, k1 * cu + i1, k1 * cu + i);
        }
    snprintf(a + len, cap - len, "]}");
    return a;
}

static vec3 mcp_t_flat_point(uint32_t i, uint32_t k, uint32_t nu, uint32_t nv) {
    (void)nu;
    (void)nv;
    return v3((float)i * 0.01f, (float)k * 0.01f, 0.0f);
}

static void test_mcp_create_mesh_big(void) {
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    char* args = mcp_t_surface_args("\"name\":\"Grande\",", 316, 316, false, mcp_t_flat_point);
    CHECK(args != NULL, "argumentos");
    if (!args) return;
    bool e = false;
    uint32_t rebuilds = g_mesh_rebuild_count;
    double t0 = tl_time_seconds();
    char* t = mcp_t_tool_big(&h, "create_mesh", args, &e);
    double dt = tl_time_seconds() - t0;
    printf("    (create_mesh pelo protocolo: 100489 vertices, %zu bytes, em %.3f s)\n", strlen(args), dt);
    CHECK(!e && strstr(t, "\"v\":100489") && g_mesh_rebuild_count == rebuilds + 1 && dt < 2.0, "100 mil em menos de 2 s: %.3f %s", dt, t);
    free(t);
    free(args);
    scene_clear(&s);
}

// A refused write leaves the mesh's data as it was (and no step: mcp_t_call_refused).
static void mcp_t_write_refused(McpHost* h, const Mesh* m, const char* tool, const char* args, const char* words) {
    uint64_t hash = mcp_t_mesh_hash(m);
    uint32_t revision = m->revision;
    mcp_t_call_refused(h, tool, args, words);
    CHECK(mcp_t_mesh_hash(m) == hash && m->revision == revision, "%s %.100s: nada mudou", tool, args);
}

static bool mcp_t_restores(Scene* s, int mi, const McpTState* u, uint64_t hash) {
    mcp_t_state_restore(s, u);
    char why[200] = "";
    return mcp_mesh_check(&s->meshes[mi], why, sizeof why) && mcp_t_mesh_hash(&s->meshes[mi]) == hash;
}

static void test_mcp_set_mesh_verts(void) {
    printf("MCP: set_mesh_verts\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    char* args = mcp_t_surface_args("\"name\":\"Plano\",", 99, 99, false, mcp_t_flat_point);
    CHECK(args != NULL, "argumentos");
    if (!args) return;
    free(mcp_t_tool_big(&h, "create_mesh", args, &e));
    free(args);
    int obj = mcp_t_find(&s, "Plano");
    CHECK(!e && obj >= 0, "o plano de 10 mil vertices");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    Mesh* m = &s.meshes[mi];
    enum { N = 10000 };
    size_t cap = (size_t)N * 32 + 256, len = 0;
    char* big = malloc(cap);
    if (!big) return;
    len += (size_t)snprintf(big + len, cap - len, "{\"object\":\"Plano\",\"topo\":%u,\"co\":[", (unsigned)m->topo_stamp);
    for (int i = 0; i < N; i++) len += (size_t)snprintf(big + len, cap - len, "%s%d,%d,2.5", i ? "," : "", i % 100, i / 100);
    snprintf(big + len, cap - len, "]}");
    McpTState before = mcp_t_state(&s);
    uint64_t hash0 = mcp_t_mesh_hash(m);
    uint32_t rebuilds = g_mesh_rebuild_count, revision = m->revision, topo = m->topo_stamp;
    g_mcp_undos = 0;
    double t0 = tl_time_seconds();
    char* t = mcp_t_tool_big(&h, "set_mesh_verts", big, &e);
    double dt = tl_time_seconds() - t0;
    printf("    (set_mesh_verts: %d vertices em %.3f s, %u reconstrucoes)\n", N, dt, g_mesh_rebuild_count - rebuilds);
    bool same = true;
    for (int i = 0; i < N; i++) same &= m->co[i].x == (float)(i % 100) && m->co[i].y == (float)(i / 100) && m->co[i].z == 2.5f;
    CHECK(!e && same && strstr(t, "\"moved\":10000"), "as posicoes: %s", t);
    CHECK(g_mcp_undos == 1 && g_mesh_rebuild_count == rebuilds && m->topo_stamp == topo && m->revision == revision + 1 && m->bmax.x == 99.0f &&
              m->bmax.z == 2.5f && dt < 1.0,
          "1 passo, 0 reconstrucoes, mesmo topo, 1 atualizacao, %.3f s", dt);
    free(t);
    uint64_t hash1 = mcp_t_mesh_hash(m);
    McpTState after = mcp_t_state(&s);
    CHECK(mcp_t_restores(&s, mi, &before, hash0), "desfazer volta as posicoes");
    CHECK(mcp_t_restores(&s, mi, &after, hash1), "refazer");
    mcp_t_state_free(&before);
    mcp_t_state_free(&after);
    // the same positions again: nothing to undo
    g_mcp_undos = 0;
    revision = m->revision;
    t = mcp_t_tool_big(&h, "set_mesh_verts", big, &e);
    CHECK(!e && strstr(t, "\"moved\":0") && g_mcp_undos == 0 && m->revision == revision, "sem mudanca, sem passo: %s", t);
    free(t);
    free(big);
    // indices + offset, then world space under a moved, scaled object
    t = mcp_t_tool(&h, "set_mesh_verts", "{\"object\":\"Plano\",\"indices\":[7,3],\"co\":[0,0,1, 0,0,2],\"offset\":true}", &e);
    CHECK(!e && m->co[7].z == 3.5f && m->co[3].z == 4.5f && m->co[4].z == 2.5f && g_mcp_undos == 1, "indices e offset: %s", t);
    free(t);
    s.objects[obj].loc = v3(10, 0, 0);
    s.objects[obj].scale = v3(2, 2, 2);
    free(mcp_t_tool(&h, "set_mesh_verts", "{\"object\":\"Plano\",\"start\":1,\"co\":[12,4,6],\"space\":\"world\"}", &e));
    CHECK(!e && fabsf(m->co[1].x - 1) < 1e-5f && fabsf(m->co[1].y - 2) < 1e-5f && fabsf(m->co[1].z - 3) < 1e-5f, "mundo");
    free(mcp_t_tool(&h, "set_mesh_verts", "{\"object\":\"Plano\",\"start\":1,\"co\":[2,0,0],\"space\":\"world\",\"offset\":true}", &e));
    CHECK(!e && fabsf(m->co[1].x - 2) < 1e-5f && fabsf(m->co[1].y - 2) < 1e-5f, "deslocamento no mundo nao leva a posicao do objeto");
    // every refusal changes nothing
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[0,0,0],\"topo\":1}", "call get_mesh again");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"indices\":[0,10000],\"co\":[1,1,1,2,2,2]}", "from 0 to 9999");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"indices\":[5,5],\"co\":[1,1,1,2,2,2]}", "repeats index 5");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"indices\":[0,1],\"co\":[1,1,1]}", "one triple per index");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"start\":9999,\"co\":[1,1,1,2,2,2]}", "past the end");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"start\":0,\"indices\":[0],\"co\":[1,1,1]}", "not both");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[1,1,1,2,\"x\",2]}", "co[4] is not a number");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[1,1]}", "3 per element");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\"}", "\"co\" is required");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[999999,0,0],\"offset\":true,\"start\":1,\"space\":\"local\",\"topo\":0}",
                        "call get_mesh again");
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[999999,0,0],\"offset\":true,\"start\":1}", "over 1e6");
    s.objects[obj].scale = v3(2, 0, 2);
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[0,0,0],\"space\":\"world\"}", "scale 0 on the Y axis");
    s.objects[obj].scale = v3(1, 1, 1);
    h.access = MCP_ACCESS_READ;
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[0,0,0]}", "read only");
    h.access = MCP_ACCESS_EDIT;
    // a corrupted mesh is refused, not written
    uint32_t keep = m->face_start[3];
    m->face_start[3] = 1;
    mcp_t_write_refused(&h, m, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[0,0,0]}", "corrupted (face 3 starts at corner 1");
    m->face_start[3] = keep;
    // shape keys and a shared mesh are said
    CHECK(shapekey_add(m, "Basis", false) == 0, "shape key");
    free(mcp_t_tool(&h, "run_operator", "{\"operator\":\"object.duplicate\",\"args\":{\"linked\":true}}", &e));
    t = mcp_t_tool(&h, "set_mesh_verts", "{\"object\":\"Plano\",\"co\":[0,0,9]}", &e);
    char want[160];
    snprintf(want, sizeof want, "\"shared_with\":[\"%s\"]", s.objects[s.object_count - 1].name);
    m = &s.meshes[mi];
    CHECK(!e && m->co[0].z == 9.0f && strstr(t, "\"shape_keys\":1") && strstr(t, want), "shape keys e malha compartilhada: %s", t);
    free(t);
    char err[200] = "";
    int cube = mcp_t_cube_object(&h);
    CHECK(cube >= 0 && multires_subdivide(&s.meshes[s.objects[cube].mesh], 0, err, sizeof err), "Multires no cubo: %s", err);
    if (cube >= 0)
        mcp_t_write_refused(&h, &s.meshes[s.objects[cube].mesh], "set_mesh_verts", "{\"object\":\"Cubo\",\"co\":[0,0,0]}", "apply or delete the Multires");
    scene_clear(&s);
}

static void test_mcp_set_mesh_data(void) {
    printf("MCP: set_mesh_data\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_cube_object(&h);
    CHECK(obj >= 0, "o cubo");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    Mesh* m = &s.meshes[mi];
    bool e = false;
    McpTState before = mcp_t_state(&s);
    uint64_t hash0 = mcp_t_mesh_hash(m);
    uint32_t rebuilds = g_mesh_rebuild_count, revision = m->revision, topo = m->topo_stamp;
    g_mcp_undos = 0;
    // everything but the materials: no rebuild, the topo stays
    char* t = mcp_t_tool(&h, "set_mesh_data",
                         "{\"object\":\"Cubo\",\"sharp\":{\"edges\":[0,1,2,3]},\"seam\":{\"edges\":[4,5]},\"crease\":{\"edges\":[0,1],\"values\":[0.25,1]},"
                         "\"bevel_weight\":{\"edges\":[2],\"value\":0.5},\"smooth\":{\"all\":true,\"value\":true}}",
                         &e);
    uint32_t creased = 0;
    for (uint32_t k = 0; k < m->edge_count; k++) creased += mesh_edge_crease(m, k) > 0.0f;
    CHECK(!e && mesh_sharp_count(m) == 4 && mesh_seam_count(m) == 2 && creased == 2 && mesh_edge_crease(m, 0) == 0.25f && mesh_edge_bweight(m, 2) == 0.5f &&
              mesh_smooth_face_count(m) == 6,
          "4 vivas, 2 costuras, vinco, peso e liso: %s", t);
    CHECK(strstr(t, "\"sharp\":{\"changed\":4,\"total\":4}") && strstr(t, "\"smooth\":{\"changed\":6,\"total\":6}") &&
              strstr(t, "\"crease\":{\"changed\":2,\"total\":2}"),
          "contagens: %s", t);
    CHECK(g_mcp_undos == 1 && g_mesh_rebuild_count == rebuilds && m->topo_stamp == topo && m->revision == revision + 1,
          "1 passo, 0 reconstrucoes, revisao +%u", m->revision - revision);
    free(t);
    uint64_t hash1 = mcp_t_mesh_hash(m);
    McpTState after = mcp_t_state(&s);
    CHECK(hash1 != hash0 && mcp_t_restores(&s, mi, &before, hash0) && mesh_sharp_count(m) == 0 && mesh_smooth_face_count(m) == 0, "desfazer");
    CHECK(mcp_t_restores(&s, mi, &after, hash1) && mesh_sharp_count(m) == 4, "refazer");
    mesh_free(&s.meshes[mi]); // ...and into an empty slot (the whole restore, with a rebuild): the creases come back too
    CHECK(mcp_t_restores(&s, mi, &after, hash1) && mesh_edge_crease(m, 1) == 1.0f && mesh_edge_bweight(m, 2) == 0.5f, "refazer num slot vazio");
    mcp_t_state_free(&before);
    mcp_t_state_free(&after);
    // by pairs, exclusive; auto smooth; crease alone bumps the revision
    uint32_t a = m->edges[7][0], b = m->edges[7][1];
    char args[300];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"sharp\":{\"pairs\":[%u,%u],\"exclusive\":true},\"auto_smooth\":30}", b, a);
    t = mcp_t_tool(&h, "set_mesh_data", args, &e);
    CHECK(!e && mesh_sharp_count(m) == 1 && mesh_edge_sharp(m, 7) && mesh_seam_count(m) == 2 && m->auto_smooth &&
              fabsf(m->auto_smooth_angle - TL_PI / 6.0f) < 1e-5f && strstr(t, "\"auto_smooth_deg\":30"),
          "pares e exclusivo; as costuras ficam: %s", t);
    free(t);
    revision = m->revision;
    free(mcp_t_tool(&h, "set_mesh_data", "{\"object\":\"Cubo\",\"crease\":{\"edges\":[3],\"value\":0.7}}", &e));
    CHECK(!e && m->revision == revision + 1 && mesh_edge_crease(m, 3) == 0.7f, "vinco sozinho sobe a revisao");
    // the same again: nothing changes, no step
    g_mcp_undos = 0;
    revision = m->revision;
    t = mcp_t_tool(&h, "set_mesh_data", "{\"object\":\"Cubo\",\"crease\":{\"edges\":[3],\"value\":0.7},\"auto_smooth\":30}", &e);
    CHECK(!e && g_mcp_undos == 0 && m->revision == revision, "sem mudanca, sem passo: %s", t);
    free(t);
    // materials: one rebuild, the slots appear on the object
    before = mcp_t_state(&s);
    hash0 = mcp_t_mesh_hash(m);
    rebuilds = g_mesh_rebuild_count;
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "set_mesh_data", "{\"object\":\"Cubo\",\"materials\":{\"faces\":[1,2],\"slot\":2},\"smooth\":{\"faces\":[0],\"value\":false},\"auto_smooth\":false}", &e);
    snprintf(args, sizeof args, "\"topo\":%u", (unsigned)m->topo_stamp);
    CHECK(!e && m->face_mat[1] == 2 && m->face_mat[0] == 0 && !mesh_face_smooth(m, 0) && !m->auto_smooth && s.objects[obj].slot_count == 3 &&
              s.objects[obj].mat_slots[2] == -1 && g_mesh_rebuild_count == rebuilds + 1 && g_mcp_undos == 1 && strstr(t, args) &&
              mesh_sharp_count(m) == 1 && mesh_seam_count(m) == 2 && mesh_edge_crease(m, 3) == 0.7f,
          "materiais: 1 reconstrucao, o resto fica: %s", t);
    free(t);
    CHECK(mcp_t_restores(&s, mi, &before, hash0), "desfazer os materiais");
    mcp_t_state_free(&before);
    // refusals: a bad field anywhere leaves the good ones unwritten too
    static const char* const bad[][2] = {
        { "{\"object\":\"Cubo\"}", "nothing to set" },
        { "{\"object\":\"Cubo\",\"sharps\":{\"edges\":[0]}}", "has no \"sharps\"" },
        { "{\"object\":\"Cubo\",\"sharp\":{\"edges\":[0],\"valor\":true}}", "has no \"valor\"" },
        { "{\"object\":\"Cubo\",\"sharp\":{\"edges\":[0]},\"seam\":{\"edges\":[12]}}", "from 0 to 11" },
        { "{\"object\":\"Cubo\",\"sharp\":{\"edges\":[0],\"pairs\":[0,1]}}", "one of the two" },
        { "{\"object\":\"Cubo\",\"sharp\":{\"pairs\":[0,6]}}", "not joined by an edge" },
        { "{\"object\":\"Cubo\",\"sharp\":{\"pairs\":[0]}}", "odd count" },
        { "{\"object\":\"Cubo\",\"sharp\":true}", "is an object" },
        { "{\"object\":\"Cubo\",\"sharp\":{\"edges\":[0]},\"crease\":{\"edges\":[0],\"value\":1.5}}", "from 0 to 1" },
        { "{\"object\":\"Cubo\",\"crease\":{\"edges\":[0,1],\"values\":[1]}}", "one per edge, 2" },
        { "{\"object\":\"Cubo\",\"smooth\":{\"faces\":[6],\"value\":true}}", "from 0 to 5" },
        { "{\"object\":\"Cubo\",\"smooth\":{\"all\":true}}", "value is required" },
        { "{\"object\":\"Cubo\",\"smooth\":{\"all\":true,\"value\":true},\"auto_smooth\":200}", "0..180" },
        { "{\"object\":\"Cubo\",\"materials\":{\"faces\":[0],\"slot\":128}}", "from 0 to 127" },
        { "{\"object\":\"Cubo\",\"materials\":{\"faces\":[0]}}", "\"faces\" and \"slot\"" },
        { "{\"object\":\"Cubo\",\"topo\":1,\"auto_smooth\":10}", "call get_mesh again" },
    };
    for (size_t k = 0; k < sizeof bad / sizeof bad[0]; k++) mcp_t_write_refused(&h, m, "set_mesh_data", bad[k][0], bad[k][1]);
    uint32_t keep = m->edges[0][0];
    m->edges[0][0] = 500;
    mcp_t_write_refused(&h, m, "set_mesh_data", "{\"object\":\"Cubo\",\"sharp\":{\"edges\":[0]}}", "corrupted (edge 0");
    m->edges[0][0] = keep;
    h.access = MCP_ACCESS_READ;
    mcp_t_write_refused(&h, m, "set_mesh_data", "{\"object\":\"Cubo\",\"auto_smooth\":10}", "read only");
    scene_clear(&s);
}

// End to end through the JSON calls: a tyre with tread grooves made by vertices and faces, read back, its tread moved
// in one batch and shaded.
#define MCP_T_TYRE_U 192
#define MCP_T_TYRE_V 48
static vec3 mcp_t_tyre_point(uint32_t i, uint32_t k, uint32_t nu, uint32_t nv) {
    float u = 2.0f * TL_PI * (float)i / (float)nu, v = 2.0f * TL_PI * (float)k / (float)nv;
    float tube = 0.14f, out = cosf(v); // out > 0.6: the tread, on the outer side
    bool groove = out > 0.6f && (i % 8 < 2 || k == 0 || k == 4 || k == nv - 4);
    if (groove) tube -= 0.018f;
    float r = 0.46f + tube * out;
    return v3(r * cosf(u), -tube * 0.9f * sinf(v), r * sinf(u)); // the axle along Y
}

// Every vertex of the object read in pages into out (n of them); the number of pages, -1 on failure.
static int mcp_t_read_verts(McpHost* h, const char* name, vec3* out, uint32_t n, uint32_t page) {
    uint32_t got = 0;
    int pages = 0;
    for (long start = 0; start >= 0 && pages < 1000; pages++) {
        char args[200];
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"what\":\"verts\",\"start\":%ld,\"count\":%u}", name, start, page);
        bool e = false;
        char* t = mcp_t_tool(h, "get_mesh", args, &e);
        JsonDoc d;
        bool ok = !e && mcp_t_json(t, &d);
        free(t);
        if (!ok) return -1;
        const JsonValue* co = json_get(&d.root, "co");
        for (size_t i = 0; i + 2 < json_len(co) && got < n; i += 3)
            out[got++] = v3((float)json_num(json_at(co, i), 0), (float)json_num(json_at(co, i + 1), 0), (float)json_num(json_at(co, i + 2), 0));
        const JsonValue* next = json_get(&d.root, "next");
        start = next && next->type == JSON_NUMBER ? (long)next->num : -1;
        json_free(&d);
    }
    return got == n ? pages : -1;
}

static void test_mcp_mesh_end_to_end(void) {
    printf("MCP: um pneu com sulcos, de ponta a ponta pelas chamadas JSON\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    enum { N = MCP_T_TYRE_U * MCP_T_TYRE_V };
    char* args = mcp_t_surface_args("\"name\":\"Pneu\",\"smooth\":true,", MCP_T_TYRE_U, MCP_T_TYRE_V, true, mcp_t_tyre_point);
    vec3* read = malloc(sizeof *read * N);
    if (!args || !read) return;
    bool e = false;
    g_mcp_undos = 0;
    uint32_t rebuilds = g_mesh_rebuild_count;
    double t0 = tl_time_seconds();
    char* t = mcp_t_tool_big(&h, "create_mesh", args, &e);
    double make = tl_time_seconds() - t0;
    int obj = mcp_t_find(&s, "Pneu");
    CHECK(!e && obj >= 0 && strstr(t, "\"total\":{\"v\":9216,\"e\":18432,\"f\":9216,\"loops\":36864}") && !strstr(t, "warnings"),
          "o pneu, fechado e sem avisos: %s", t);
    free(t);
    free(args);
    if (obj < 0) {
        free(read);
        scene_clear(&s);
        return;
    }
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    double volume = 0; // outward faces: a positive volume
    for (uint32_t f = 0; f < m->face_count; f++) {
        const uint32_t* l = m->loops + m->face_start[f];
        for (uint32_t i = 1; i + 1 < m->face_size[f]; i++) volume += v3_dot(m->co[l[0]], v3_cross(m->co[l[i]], m->co[l[i + 1]])) / 6.0;
    }
    CHECK(volume > 0.05 && volume < 0.3, "faces para fora, volume %.4f", volume);
    t0 = tl_time_seconds();
    int pages = mcp_t_read_verts(&h, "Pneu", read, N, 3000);
    double readback = tl_time_seconds() - t0;
    bool same = pages == 4;
    for (uint32_t v = 0; same && v < N; v++) same = v3_len(v3_sub(read[v], m->co[v])) < 2e-5f;
    CHECK(same, "lido de volta em %d paginas, os %d vertices iguais", pages, N);
    // the tread's vertices out by 2 cm along their radius, in one batch
    size_t cap = (size_t)N * 80 + 256, li = 0, lc = 0;
    char *idx = malloc(cap), *co = malloc(cap), *move = malloc(2 * cap + 256);
    if (!idx || !co || !move) return;
    uint32_t moved = 0;
    idx[0] = co[0] = '\0';
    for (uint32_t v = 0; same && v < N; v++) {
        float r = sqrtf(read[v].x * read[v].x + read[v].z * read[v].z);
        if (r < 0.56f) continue;
        li += (size_t)snprintf(idx + li, cap - li, "%s%u", moved ? "," : "", v);
        lc += (size_t)snprintf(co + lc, cap - lc, "%s%.6g,0,%.6g", moved ? "," : "", 0.02f * read[v].x / r, 0.02f * read[v].z / r);
        moved++;
    }
    snprintf(move, 2 * cap + 256, "{\"object\":\"Pneu\",\"topo\":%u,\"offset\":true,\"indices\":[%s],\"co\":[%s]}", (unsigned)m->topo_stamp, idx, co);
    McpTState before = mcp_t_state(&s);
    uint64_t hash0 = mcp_t_mesh_hash(m);
    uint32_t made_rebuilds = g_mesh_rebuild_count - rebuilds;
    rebuilds = g_mesh_rebuild_count;
    float top = m->bmax.x;
    t0 = tl_time_seconds();
    t = mcp_t_tool_big(&h, "set_mesh_verts", move, &e);
    double batch = tl_time_seconds() - t0;
    char want[40];
    snprintf(want, sizeof want, "\"moved\":%u", moved);
    CHECK(!e && moved > 1000 && strstr(t, want) && fabsf(m->bmax.x - top - 0.02f) < 1e-3f && g_mesh_rebuild_count == rebuilds,
          "%u vertices da banda movidos (%.4f -> %.4f): %s", moved, top, m->bmax.x, t);
    free(t);
    uint64_t hash1 = mcp_t_mesh_hash(m);
    t0 = tl_time_seconds();
    t = mcp_t_tool(&h, "set_mesh_data", "{\"object\":\"Pneu\",\"auto_smooth\":35}", &e);
    double shade = tl_time_seconds() - t0;
    CHECK(!e && m->auto_smooth && made_rebuilds == 1 && g_mcp_undos == 3, "3 chamadas que mudam, 3 passos (%d), 1 reconstrucao na criacao (%u)",
          g_mcp_undos, made_rebuilds);
    free(t);
    char why[200] = "";
    CHECK(mcp_mesh_check(m, why, sizeof why), "integra no fim: %s", why);
    CHECK(mcp_t_restores(&s, s.objects[obj].mesh, &before, hash0), "desfazer os dois ultimos passos");
    (void)hash1;
    printf("    (pneu de %d vertices: criar %.3f s, ler em %d paginas %.3f s, mover %u em lote %.3f s, sombreamento %.3f s)\n", N, make, pages, readback,
           moved, batch, shade);
    CHECK(make < 1.0 && readback < 1.0 && batch < 1.0 && shade < 1.0, "cada etapa em menos de 1 s");
    mcp_t_state_free(&before);
    free(idx);
    free(co);
    free(move);
    free(read);
    scene_clear(&s);
}

static void test_mcp_wnormal(void); // test_mcp_wnormal.c

static void test_mcp_mesh_all(void) {
    test_mcp_wnormal();
    test_mcp_mesh_validate();
    test_mcp_mesh_core();
    test_mcp_get_mesh();
    test_mcp_create_mesh();
    test_mcp_create_mesh_big();
    test_mcp_set_mesh_verts();
    test_mcp_set_mesh_data();
    test_mcp_mesh_end_to_end();
}

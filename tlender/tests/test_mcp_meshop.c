// MCP tests of mesh_select and mesh_op (tlender_tests mcp-meshop). Included by test_core.c after test_mcp.c and
// test_mcp_mesh.c (the cube, state and hash helpers). The cube is create_object's: side 2, centered.
#include "mesh_ops.h"

extern void (*g_mcp_meshop_fault)(Mesh* m);

typedef struct McpTOp {
    Scene s;
    McpHost h;
    int obj;
} McpTOp;

static Mesh* mcp_t_op_mesh(McpTOp* t) { return &t->s.meshes[t->s.objects[t->obj].mesh]; }

static bool mcp_t_op_begin(McpTOp* t) {
    scene_init_empty(&t->s);
    t->h = mcp_t_host(&t->s, MCP_ACCESS_EDIT);
    t->obj = mcp_t_cube_object(&t->h);
    CHECK(t->obj >= 0, "o cubo");
    g_mcp_undos = 0;
    return t->obj >= 0;
}

// The vertex at p, UINT32_MAX when none.
static uint32_t mcp_t_vert_at(const Mesh* m, float x, float y, float z) {
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (fabsf(m->co[v].x - x) < 1e-4f && fabsf(m->co[v].y - y) < 1e-4f && fabsf(m->co[v].z - z) < 1e-4f) return v;
    return UINT32_MAX;
}

// How many vertices have coordinate `axis` equal to value.
static uint32_t mcp_t_verts_with(const Mesh* m, int axis, float value) {
    uint32_t n = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        const float p[3] = { m->co[v].x, m->co[v].y, m->co[v].z };
        n += fabsf(p[axis] - value) < 1e-4f;
    }
    return n;
}

// The face whose center is at (x, y, z), UINT32_MAX when none.
static uint32_t mcp_t_face_at(const Mesh* m, float x, float y, float z) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        vec3 c = mesh_face_center(m, f);
        if (fabsf(c.x - x) < 1e-4f && fabsf(c.y - y) < 1e-4f && fabsf(c.z - z) < 1e-4f) return f;
    }
    return UINT32_MAX;
}

// The edge between the vertices at a and b, UINT32_MAX when none.
static uint32_t mcp_t_edge_between(const Mesh* m, vec3 a, vec3 b) {
    uint32_t x = mcp_t_vert_at(m, a.x, a.y, a.z), y = mcp_t_vert_at(m, b.x, b.y, b.z);
    return x == UINT32_MAX || y == UINT32_MAX ? UINT32_MAX : mesh_find_edge(m, x, y);
}

// The "created" / "selected" list of the answer as numbers; how many (-1: missing).
static int mcp_t_list(const char* text, const char* group, const char* key, uint32_t* out, int cap) {
    JsonDoc d;
    if (!mcp_t_json(text, &d)) return -1;
    const JsonValue* a = json_get(json_get(&d.root, group), key);
    int n = a && a->type == JSON_ARRAY ? (int)a->count : -1;
    for (int i = 0; i < n && i < cap; i++) out[i] = (uint32_t)json_num(&a->items[i], 0);
    json_free(&d);
    return n;
}

// The operation runs: one undo step, a sound mesh with these counts; the answer (the caller frees it).
static char* mcp_t_op(McpTOp* t, const char* tool, const char* args, uint32_t v, uint32_t e, uint32_t f) {
    int undos = g_mcp_undos;
    bool err = false;
    char* out = mcp_t_tool(&t->h, tool, args, &err);
    const Mesh* m = mcp_t_op_mesh(t);
    char why[200] = "";
    bool sound = mcp_mesh_check(m, why, sizeof why);
    CHECK(!err && sound && g_mcp_undos == undos + 1 && m->vert_count == v && m->edge_count + m->loose_count == e && m->face_count == f,
          "%s %s: %u/%u/%u (esperado %u/%u/%u), %d passos %s: %.600s", tool, args, m->vert_count, m->edge_count + m->loose_count, m->face_count,
          v, e, f, g_mcp_undos - undos, why, out);
    return out;
}

// Refused: the error has the words, no undo step, the mesh (selection included) as it was.
static void mcp_t_op_refused(McpTOp* t, const char* tool, const char* args, const char* words) {
    uint64_t hash = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    int undos = g_mcp_undos;
    bool err = false;
    char* out = mcp_t_tool(&t->h, tool, args, &err);
    CHECK(err && strstr(out, words) && g_mcp_undos == undos && mcp_t_mesh_hash(mcp_t_op_mesh(t)) == hash,
          "%s %s: recusada com \"%s\" sem mudar nada: %.500s", tool, args, words, out);
    free(out);
}

// The call, then undo brings the very mesh back and redo the result.
static char* mcp_t_op_undo(McpTOp* t, const char* args, uint32_t v, uint32_t e, uint32_t f) {
    McpTState before = mcp_t_state(&t->s);
    uint64_t h0 = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    char* out = mcp_t_op(t, "mesh_op", args, v, e, f);
    McpTState after = mcp_t_state(&t->s);
    uint64_t h1 = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    mcp_t_state_restore(&t->s, &before);
    uint64_t u = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    mcp_t_state_restore(&t->s, &after);
    uint64_t r = mcp_t_mesh_hash(mcp_t_op_mesh(t));
    CHECK(u == h0 && r == h1, "%s: desfazer traz a malha de antes e refazer a de depois (%d, %d)", args, u == h0, r == h1);
    mcp_t_state_free(&before);
    mcp_t_state_free(&after);
    return out;
}

static void test_mcp_mesh_select(void) {
    printf("MCP: mesh_select\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":false}", NULL));
    CHECK(mesh_selected_vert_count(m) == 0, "nada selecionado");
    g_mcp_undos = 0;
    uint32_t top = mcp_t_face_at(m, 0, 0, 1);
    char args[200];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"faces\":[%u]}", top);
    char* out = mcp_t_op(&t, "mesh_select", args, 8, 12, 6);
    CHECK(strstr(out, "\"selected\":{\"v\":4,\"e\":4,\"f\":1}") && strstr(out, "\"topo\":") && !strstr(out, "implied"), "uma face: %s", out);
    free(out);
    CHECK(mesh_face_selected(m, top) && mesh_selected_vert_count(m) == 4, "a face de cima");
    bool err = false;
    out = mcp_t_tool(&t.h, "mesh_select", args, &err);
    CHECK(!err && g_mcp_undos == 1, "a mesma selecao de novo nao cria passo (%d): %s", g_mcp_undos, out);
    free(out);
    uint32_t bottom = mcp_t_face_at(m, 0, 0, -1);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"faces\":[%u],\"mode\":\"add\"}", bottom);
    out = mcp_t_op(&t, "mesh_select", args, 8, 12, 6);
    CHECK(strstr(out, "\"v\":8,\"e\":12,\"f\":6") && strstr(out, "\"implied_faces\":[") && strstr(out, "\"implied_faces_total\":4"),
          "cima e baixo: as 4 dos lados vem junto: %s", out);
    free(out);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"faces\":[%u],\"mode\":\"remove\"}", bottom);
    out = mcp_t_op(&t, "mesh_select", args, 8, 12, 6);
    CHECK(strstr(out, "\"selected\":{\"v\":4,\"e\":4,\"f\":1}"), "tirar a de baixo: %s", out);
    free(out);
    out = mcp_t_op(&t, "mesh_select", "{\"object\":\"Cubo\",\"verts\":[0]}", 8, 12, 6);
    CHECK(strstr(out, "\"selected\":{\"v\":1,\"e\":0,\"f\":0}"), "um vertice: %s", out);
    free(out);
    out = mcp_t_op(&t, "mesh_select", "{\"object\":\"Cubo\",\"edges\":[0]}", 8, 12, 6);
    CHECK(strstr(out, "\"selected\":{\"v\":2,\"e\":1,\"f\":0}"), "uma aresta: %s", out);
    free(out);
    out = mcp_t_op(&t, "mesh_select", "{\"object\":\"Cubo\",\"all\":true}", 8, 12, 6);
    CHECK(strstr(out, "\"selected\":{\"v\":8,\"e\":12,\"f\":6}"), "tudo: %s", out);
    free(out);
    out = mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":false,\"mode\":\"add\"}", &err);
    CHECK(!err && mesh_selected_vert_count(m) == 8, "somar nada nao desmarca: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\"}", "give one of");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"verts\":[8]}", "from 0 to 7");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"edges\":[12]}", "from 0 to 11");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[6]}", "from 0 to 5");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[-1]}", "from 0 to 5");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[1,1]}", "repeats");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[1],\"verts\":[1]}", "one list only");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[1],\"mode\":\"toggle\"}", "set, add or remove");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[1],\"topo\":999999}", "call get_mesh again");
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"face\":[1]}", "has no \"face\"");
    t.h.access = MCP_ACCESS_READ;
    mcp_t_op_refused(&t, "mesh_select", "{\"object\":\"Cubo\",\"all\":true}", "read only");
    scene_clear(&t.s);
}

static void test_mcp_op_extrude(void) {
    printf("MCP: mesh_op extrude\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    uint32_t top = mcp_t_face_at(m, 0, 0, 1);
    uint32_t topo = m->topo_stamp;
    char args[300];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[%u],\"params\":{\"offset\":0.5},\"topo\":%u}", top, topo);
    char* out = mcp_t_op_undo(&t, args, 12, 20, 10);
    m = mcp_t_op_mesh(&t);
    CHECK(strstr(out, "\"stable\":{\"verts\":true,\"faces\":false}") &&
              strstr(out, "\"total\":{\"v\":12,\"e\":20,\"f\":10}"),
          "vertices antigos valem: %s", out);
    CHECK(mcp_t_verts_with(m, 2, 1.5f) == 4 && mcp_t_verts_with(m, 2, 1.0f) == 4 && mcp_t_verts_with(m, 2, -1.0f) == 4,
          "4 vertices novos em z = 1,5");
    uint32_t nv[16], nf[16], sv[16], sf[16];
    int cv = mcp_t_list(out, "created", "verts", nv, 16), cf = mcp_t_list(out, "created", "faces", nf, 16);
    int selv = mcp_t_list(out, "selected", "verts", sv, 16), self = mcp_t_list(out, "selected", "faces", sf, 16);
    CHECK(cv == 4 && nv[0] == 8 && nv[3] == 11 && cf == 5, "criados: vertices 8..11 e 5 faces (%d, %d)", cv, cf);
    CHECK(selv == 4 && sv[0] == 8 && self == 1 && sf[0] == mcp_t_face_at(m, 0, 0, 1.5f), "a tampa fica selecionada (%d, %d)", selv, self);
    free(out);
    // the old topo is refused now
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[0],\"params\":{\"offset\":0.5},\"topo\":%u}", topo);
    mcp_t_op_refused(&t, "mesh_op", args, "call get_mesh again");
    // move instead of offset, on the selection (no list): the operator's own rebuild is the only one
    uint32_t rebuilds = g_mesh_rebuild_count;
    out = mcp_t_op(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"params\":{\"move\":[0.25,0,1]}}", 16, 28, 14);
    m = mcp_t_op_mesh(&t);
    CHECK(mcp_t_verts_with(m, 2, 2.5f) == 4 && mcp_t_vert_at(m, 1.25f, 1, 2.5f) != UINT32_MAX && mcp_t_vert_at(m, -0.75f, -1, 2.5f) != UINT32_MAX,
          "movidos por [0.25,0,1] sobre a selecao");
    CHECK(g_mesh_rebuild_count == rebuilds + 1, "1 reconstrucao (%u)", g_mesh_rebuild_count - rebuilds);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[0],\"params\":{\"offset\":1,\"move\":[0,0,1]}}", "not both");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[99]}", "from 0 to 13");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[]}", "empty");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"params\":{\"ofset\":1}}", "has no \"ofset\"");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"offset\":1}", "has no \"offset\"");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"params\":{\"move\":[0,1]}}", "[x,y,z]");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"verts\":[0],\"params\":{\"offset\":1}}", "use \"move\"");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"gira\"}", "The operations: extrude");
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":false}", NULL));
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\"}", "changed nothing");
    scene_clear(&t.s);
    // faces 0 and 1 drag the others in: refused, unless allowed
    if (!mcp_t_op_begin(&t)) return;
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[%u,%u],\"params\":{\"move\":[0,0,1]}}", mcp_t_face_at(m, 0, 0, 1),
             mcp_t_face_at(m, 0, 0, -1));
    mcp_t_op_refused(&t, "mesh_op", args, "also selects 4 more");
    // an edges list that selects other edges too
    char two[200];
    snprintf(two, sizeof two, "{\"object\":\"Cubo\",\"op\":\"extrude\",\"edges\":[%u,%u]}", mcp_t_edge_between(m, v3(-1, -1, 1), v3(1, -1, 1)),
             mcp_t_edge_between(m, v3(-1, 1, 1), v3(1, 1, 1)));
    mcp_t_op_refused(&t, "mesh_op", two, "also selects 2 more");
    scene_clear(&t.s);
    // one edge of a plane becomes a quad
    if (!mcp_t_op_begin(&t)) return;
    free(mcp_t_tool(&t.h, "create_object", "{\"type\":\"plane\",\"name\":\"Plano\"}", NULL));
    t.obj = mcp_t_find(&t.s, "Plano");
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Plano\",\"op\":\"extrude\",\"edges\":[%u],\"params\":{\"move\":[0,0,1]}}",
             mcp_t_edge_between(m, v3(-1, -1, 0), v3(1, -1, 0)));
    out = mcp_t_op(&t, "mesh_op", args, 6, 7, 2);
    CHECK(strstr(out, "\"stable\":{\"verts\":true,\"faces\":true}") && mcp_t_list(out, "created", "faces", nf, 16) == 1 && nf[0] == 1, "aresta: %s",
          out);
    free(out);
    scene_clear(&t.s);
}

static void test_mcp_op_individual_inset(void) {
    printf("MCP: mesh_op extrude_individual e inset\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    char args[300];
    uint32_t top = mcp_t_face_at(m, 0, 0, 1);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"inset\",\"faces\":[%u],\"params\":{\"thickness\":0.25}}", top);
    char* out = mcp_t_op_undo(&t, args, 12, 20, 10);
    m = mcp_t_op_mesh(&t);
    CHECK(mcp_t_vert_at(m, 0.75f, 0.75f, 1) != UINT32_MAX && mcp_t_vert_at(m, -0.75f, -0.75f, 1) != UINT32_MAX &&
              mcp_t_vert_at(m, 0.75f, -0.75f, 1) != UINT32_MAX && mcp_t_vert_at(m, -0.75f, 0.75f, 1) != UINT32_MAX,
          "o quadrado de dentro a 0,25 das bordas");
    uint32_t nv[16], nf[16], sf[16];
    int cv = mcp_t_list(out, "created", "verts", nv, 16), cf = mcp_t_list(out, "created", "faces", nf, 16);
    int self = mcp_t_list(out, "selected", "faces", sf, 16);
    CHECK(cv == 4 && cf == 5 && self == 1 && strstr(out, "\"stable\":{\"verts\":true"), "4 vertices e 5 faces novas ou refeitas (%d, %d, %d): %s", cv,
          cf, self, out);
    CHECK(self == 1 && fabsf(mesh_face_center(m, sf[0]).z - 1) < 1e-5f && fabsf(mesh_face_center(m, sf[0]).x) < 1e-5f,
          "a face de dentro fica selecionada");
    free(out);
    // depth on the inner face (the selection)
    out = mcp_t_op(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"inset\",\"params\":{\"thickness\":0.25,\"depth\":-0.5}}", 16, 28, 14);
    CHECK(mcp_t_verts_with(mcp_t_op_mesh(&t), 2, 0.5f) == 4, "afundada 0,5: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"inset\",\"faces\":[0]}", "needs \"thickness\"");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"inset\",\"faces\":[0],\"params\":{\"thickness\":-1}}", "from 0 to");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"inset\",\"faces\":[0],\"params\":{\"thickness\":0.1,\"individual\":1}}",
                     "true or false");
    scene_clear(&t.s);
    // each face of the cube on its own: 6 x 4 new vertices
    if (!mcp_t_op_begin(&t)) return;
    out = mcp_t_op_undo(&t, "{\"object\":\"Cubo\",\"op\":\"extrude_individual\",\"faces\":[0,1,2,3,4,5],\"allow_implied\":true,"
                            "\"params\":{\"offset\":0.5}}",
                        32, 60, 30);
    m = mcp_t_op_mesh(&t);
    CHECK(mcp_t_verts_with(m, 2, 1.5f) == 4 && mcp_t_verts_with(m, 2, -1.5f) == 4 && mcp_t_verts_with(m, 0, 1.5f) == 4, "as 6 tampas a 0,5: %s", out);
    free(out);
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":false}", NULL));
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude_individual\"}", "pass \"faces\"");
    scene_clear(&t.s);
}

static void mcp_t_break_loop(Mesh* m) { m->loops[1] = 5000; }
static void mcp_t_break_nan(Mesh* m) { m->co[m->vert_count - 1].z = NAN; }

static void test_mcp_op_delete_atomic(void) {
    printf("MCP: mesh_op delete, malha quebrada restaurada\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    char args[300];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"delete\",\"faces\":[%u]}", mcp_t_face_at(m, 0, 0, 1));
    char* out = mcp_t_op_undo(&t, args, 8, 12, 5);
    CHECK(strstr(out, "\"stable\":{\"verts\":true,\"faces\":false}") || strstr(out, "\"stable\":{\"verts\":true"), "face apagada: %s", out);
    free(out);
    CHECK(mcp_t_face_at(mcp_t_op_mesh(&t), 0, 0, 1) == UINT32_MAX, "a de cima saiu");
    // a vertex takes its faces and edges
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    out = mcp_t_op_undo(&t, "{\"object\":\"Cubo\",\"op\":\"delete\",\"verts\":[0]}", 7, 9, 3);
    uint32_t nv[16], nf[16];
    CHECK(mcp_t_list(out, "created", "verts", nv, 16) == 0 && mcp_t_list(out, "created", "faces", nf, 16) == 0, "apagar nao cria nada: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"delete\"}", "params.domain");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"delete\",\"verts\":[0],\"params\":{\"domain\":\"tudo\"}}", "params.domain");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"delete\",\"verts\":[7]}", "from 0 to 6");
    scene_clear(&t.s);
    // a result that fails the check never stays
    if (!mcp_t_op_begin(&t)) return;
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"verts\":[3]}", NULL));
    g_mcp_meshop_fault = mcp_t_break_loop;
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[0],\"params\":{\"offset\":1}}", "put back as it was");
    g_mcp_meshop_fault = mcp_t_break_nan;
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"inset\",\"faces\":[0],\"params\":{\"thickness\":0.2}}", "is not finite");
    g_mcp_meshop_fault = NULL;
    char why[200] = "";
    m = mcp_t_op_mesh(&t);
    CHECK(mcp_mesh_check(m, why, sizeof why) && m->vert_count == 8 && m->face_count == 6 && mesh_selected_vert_count(m) == 1 && m->vsel[3],
          "o cubo como estava, selecao junto %s", why);
    // read only and Multires
    t.h.access = MCP_ACCESS_READ;
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[0]}", "read only");
    t.h.access = MCP_ACCESS_EDIT;
    // a shared mesh is named in the answer
    Object* o = scene_new_object(&t.s, OBJ_MESH, "Gemeo", v3(5, 0, 0));
    if (o) {
        o->mesh = t.s.objects[t.obj].mesh;
        t.s.meshes[o->mesh].refcount = 2;
        out = mcp_t_op(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"extrude\",\"faces\":[0],\"params\":{\"offset\":1}}", 12, 20, 10);
        CHECK(strstr(out, "\"shared_with\":[\"Gemeo\"]"), "malha compartilhada: %s", out);
        free(out);
    }
    scene_clear(&t.s);
}

// All of these places have a vertex.
static bool mcp_t_has_verts(const Mesh* m, const float* co, int n) {
    for (int i = 0; i < n; i++)
        if (mcp_t_vert_at(m, co[3 * i], co[3 * i + 1], co[3 * i + 2]) == UINT32_MAX) {
            printf("    falta o vertice (%g, %g, %g)\n", co[3 * i], co[3 * i + 1], co[3 * i + 2]);
            return false;
        }
    return true;
}

// "[a,b,c,d]": the cube's four edges along z.
static void mcp_t_vertical_edges(const Mesh* m, char* out, size_t cap) {
    uint32_t e[4];
    for (int i = 0; i < 4; i++) {
        float x = (i & 1) ? 1.0f : -1.0f, y = (i & 2) ? 1.0f : -1.0f;
        e[i] = mcp_t_edge_between(m, v3(x, y, -1), v3(x, y, 1));
    }
    snprintf(out, cap, "[%u,%u,%u,%u]", e[0], e[1], e[2], e[3]);
}

static void test_mcp_op_bevel(void) {
    printf("MCP: mesh_op bevel\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    char args[400], list[80];
    uint32_t one = mcp_t_edge_between(m, v3(1, 1, -1), v3(1, 1, 1));
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[%u],\"params\":{\"offset\":0.2}}", one);
    char* out = mcp_t_op_undo(&t, args, 10, 15, 7);
    m = mcp_t_op_mesh(&t);
    static const float cut[] = { 0.8f, 1, 1, 1, 0.8f, 1, 0.8f, 1, -1, 1, 0.8f, -1 };
    uint32_t nv[64], nf[64];
    CHECK(mcp_t_has_verts(m, cut, 4) && mcp_t_vert_at(m, 1, 1, 1) == UINT32_MAX, "o canto cortado a 0,2");
    CHECK(strstr(out, "\"stable\":{\"verts\":false") && mcp_t_list(out, "created", "verts", nv, 64) == 4 &&
              mcp_t_list(out, "created", "faces", nf, 64) >= 1,
          "4 vertices novos, os indices nao valem mais: %s", out);
    free(out);
    scene_clear(&t.s);
    // the four vertical edges only: their vertices are all of the cube's, the other eight edges stay sharp
    if (!mcp_t_op_begin(&t)) return;
    m = mcp_t_op_mesh(&t);
    mcp_t_vertical_edges(m, list, sizeof list);
    uint32_t kept = mcp_t_edge_between(m, v3(-1, -1, 1), v3(1, -1, 1));
    mesh_set_edge_bweight(m, kept, 0.25f);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":%s,\"params\":{\"offset\":0.25}}", list);
    out = mcp_t_op_undo(&t, args, 16, 24, 10);
    m = mcp_t_op_mesh(&t);
    static const float oct[] = { 0.75f, 1, 1,   1, 0.75f, 1,   -0.75f, 1, 1,   -1, 0.75f, 1,
                                 0.75f, -1, -1, 1, -0.75f, -1, -0.75f, -1, -1, -1, -0.75f, -1 };
    CHECK(mcp_t_has_verts(m, oct, 8) && mcp_t_verts_with(m, 2, 1) == 8 && mcp_t_verts_with(m, 2, -1) == 8, "um prisma de 8 lados: %s", out);
    int sides = 0, ones = 0;
    float sum = 0;
    for (uint32_t f = 0; f < m->face_count; f++) sides += m->face_size[f] == 8;
    for (uint32_t e = 0; e < m->edge_count; e++) {
        sum += mesh_edge_bweight(m, e);
        ones += mesh_edge_bweight(m, e) > 0.5f;
    }
    CHECK(sides == 2 && !ones && (fabsf(sum - 0.25f) < 1e-6f || strstr(out, "\"lost_bevel_weights\":1")),
          "tampa e fundo octogonais; sem sobra do peso 1 e o que havia fica ou e avisado (%d, %g): %s", sides, sum, out);
    free(out);
    scene_clear(&t.s);
    // every edge
    if (!mcp_t_op_begin(&t)) return;
    out = mcp_t_op(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[0,1,2,3,4,5,6,7,8,9,10,11],\"params\":{\"offset\":0.2}}", 24, 48, 26);
    CHECK(mcp_t_verts_with(mcp_t_op_mesh(&t), 0, 1) == 4 && mcp_t_verts_with(mcp_t_op_mesh(&t), 0, 0.8f) == 8, "chanfro em tudo: %s", out);
    free(out);
    scene_clear(&t.s);
    // segments
    if (!mcp_t_op_begin(&t)) return;
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[%u],\"params\":{\"offset\":0.5,\"segments\":2}}",
             mcp_t_edge_between(m, v3(1, 1, -1), v3(1, 1, 1)));
    free(mcp_t_op(&t, "mesh_op", args, 12, 18, 8));
    scene_clear(&t.s);
    // one vertex
    if (!mcp_t_op_begin(&t)) return;
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"bevel\",\"verts\":[%u],\"params\":{\"offset\":0.5,\"vertices\":true}}",
             mcp_t_vert_at(m, 1, 1, 1));
    out = mcp_t_op(&t, "mesh_op", args, 10, 15, 7);
    static const float corner[] = { 0.5f, 1, 1, 1, 0.5f, 1, 1, 1, 0.5f };
    CHECK(mcp_t_has_verts(mcp_t_op_mesh(&t), corner, 3), "um canto: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[0]}", "needs params.offset");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[15],\"params\":{\"offset\":0.1}}", "from 0 to 14");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[0],\"params\":{\"offset\":0.1,\"segments\":0}}",
                     "from 1 to 100");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bevel\",\"edges\":[0],\"params\":{\"offset\":0.1,\"profile\":2}}",
                     "from 0 to 1");
    scene_clear(&t.s);
}

static void test_mcp_op_loopcut_subdivide(void) {
    printf("MCP: mesh_op loopcut e subdivide\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    Mesh* m = mcp_t_op_mesh(&t);
    char args[300];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"params\":{\"edge\":%u}}",
             mcp_t_edge_between(m, v3(1, 1, -1), v3(1, 1, 1)));
    char* out = mcp_t_op_undo(&t, args, 12, 20, 10);
    m = mcp_t_op_mesh(&t);
    static const float mid[] = { 1, 1, 0, -1, 1, 0, 1, -1, 0, -1, -1, 0 };
    uint32_t nv[64], sv[64];
    int cv = mcp_t_list(out, "created", "verts", nv, 64), selv = mcp_t_list(out, "selected", "verts", sv, 64);
    CHECK(mcp_t_has_verts(m, mid, 4) && strstr(out, "\"stable\":{\"verts\":true,\"faces\":false}") && cv == 4 && nv[0] == 8 && selv == 4 && sv[0] == 8,
          "o laco no meio, vertices 8..11 novos e selecionados: %s", out);
    free(out);
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"params\":{\"edge\":%u,\"cuts\":2}}",
             mcp_t_edge_between(m, v3(1, 1, -1), v3(1, 1, 1)));
    free(mcp_t_op(&t, "mesh_op", args, 16, 28, 14));
    m = mcp_t_op_mesh(&t);
    CHECK(mcp_t_verts_with(m, 2, 1.0f / 3.0f) == 4 && mcp_t_verts_with(m, 2, -1.0f / 3.0f) == 4, "dois cortes em tercos");
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"params\":{\"edge\":%u,\"slide\":0.5}}",
             mcp_t_edge_between(m, v3(1, 1, -1), v3(1, 1, 1)));
    free(mcp_t_op(&t, "mesh_op", args, 12, 20, 10));
    m = mcp_t_op_mesh(&t);
    CHECK(mcp_t_verts_with(m, 2, 0.5f) == 4 || mcp_t_verts_with(m, 2, -0.5f) == 4, "deslizado ate 0,5");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"loopcut\"}", "needs params.edge");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"params\":{\"edge\":20}}", "from 0 to 19");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"edges\":[0],\"params\":{\"edge\":0}}", "takes no list");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"params\":{\"edge\":0,\"cuts\":2,\"slide\":0.5}}", "single cut");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"loopcut\",\"params\":{\"edge\":0,\"cuts\":101}}", "from 1 to 100");
    free(mcp_t_tool(&t.h, "create_mesh", "{\"name\":\"Tri\",\"verts\":[0,0,0,1,0,0,0,1,0],\"faces\":[[0,1,2]]}", NULL));
    t.obj = mcp_t_find(&t.s, "Tri");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Tri\",\"op\":\"loopcut\",\"params\":{\"edge\":0}}", "no ring of quads");
    scene_clear(&t.s);
    // subdivide: the whole cube, then one face of a plane
    if (!mcp_t_op_begin(&t)) return;
    out = mcp_t_op_undo(&t, "{\"object\":\"Cubo\",\"op\":\"subdivide\",\"faces\":[0,1,2,3,4,5]}", 26, 48, 24);
    static const float centers[] = { 0, 0, 1, 0, 0, -1, 1, 0, 0, -1, 0, 0, 0, 1, 0, 0, -1, 0, 1, 1, 0 };
    CHECK(mcp_t_has_verts(mcp_t_op_mesh(&t), centers, 7) && strstr(out, "\"stable\":{\"verts\":true"), "centros e meios: %s", out);
    free(out);
    free(mcp_t_tool(&t.h, "create_object", "{\"type\":\"plane\",\"name\":\"Plano\"}", NULL));
    t.obj = mcp_t_find(&t.s, "Plano");
    g_mcp_undos = 0;
    free(mcp_t_op(&t, "mesh_op", "{\"object\":\"Plano\",\"op\":\"subdivide\",\"faces\":[0],\"params\":{\"cuts\":3}}", 25, 40, 16));
    CHECK(mcp_t_verts_with(mcp_t_op_mesh(&t), 0, -0.5f) == 5 && mcp_t_verts_with(mcp_t_op_mesh(&t), 1, 0.5f) == 5, "grade 4 x 4");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Plano\",\"op\":\"subdivide\",\"faces\":[0],\"params\":{\"cuts\":0}}", "from 1 to 100");
    scene_clear(&t.s);
}

#define MCP_T_TWO_SQUARES \
    "{\"name\":\"Dois\",\"verts\":[-1,-1,0,1,-1,0,1,1,0,-1,1,0,-1,-1,2,1,-1,2,1,1,2,-1,1,2],\"faces\":[[0,3,2,1],[4,5,6,7]]}"

static void test_mcp_op_bridge_fill(void) {
    printf("MCP: mesh_op bridge, fill e grid_fill\n");
    static McpTOp t;
    if (!mcp_t_op_begin(&t)) return;
    // two squares facing away from each other
    free(mcp_t_tool(&t.h, "create_mesh", MCP_T_TWO_SQUARES, NULL));
    t.obj = mcp_t_find(&t.s, "Dois");
    if (t.obj < 0) {
        CHECK(false, "os dois quadrados");
        scene_clear(&t.s);
        return;
    }
    char* out = mcp_t_op_undo(&t, "{\"object\":\"Dois\",\"op\":\"bridge\",\"faces\":[0,1]}", 8, 12, 6);
    Mesh* m = mcp_t_op_mesh(&t);
    CHECK(mcp_t_face_at(m, 1, 0, 1) != UINT32_MAX && mcp_t_face_at(m, -1, 0, 1) != UINT32_MAX && mcp_t_face_at(m, 0, 1, 1) != UINT32_MAX &&
              mcp_t_face_at(m, 0, -1, 1) != UINT32_MAX,
          "4 paredes: %s", out);
    free(out);
    // fill closes an end again once its face is gone
    char args[200];
    snprintf(args, sizeof args, "{\"object\":\"Dois\",\"op\":\"delete\",\"faces\":[%u]}", mcp_t_face_at(m, 0, 0, 2));
    free(mcp_t_op(&t, "mesh_op", args, 8, 12, 5));
    m = mcp_t_op_mesh(&t);
    snprintf(args, sizeof args, "{\"object\":\"Dois\",\"op\":\"fill\",\"verts\":[%u,%u,%u,%u]}", mcp_t_vert_at(m, -1, -1, 2),
             mcp_t_vert_at(m, 1, -1, 2), mcp_t_vert_at(m, 1, 1, 2), mcp_t_vert_at(m, -1, 1, 2));
    out = mcp_t_op_undo(&t, args, 8, 12, 6);
    uint32_t nf[16];
    CHECK(mcp_t_face_at(mcp_t_op_mesh(&t), 0, 0, 2) != UINT32_MAX && mcp_t_list(out, "created", "faces", nf, 16) == 1 && nf[0] == 5 &&
              strstr(out, "\"stable\":{\"verts\":true,\"faces\":true}"),
          "a tampa e a face 5: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Dois\",\"op\":\"fill\",\"verts\":[0]}", "changed nothing");
    scene_clear(&t.s);
    // bridge with one cut
    if (!mcp_t_op_begin(&t)) return;
    free(mcp_t_tool(&t.h, "create_mesh", MCP_T_TWO_SQUARES, NULL));
    t.obj = mcp_t_find(&t.s, "Dois");
    g_mcp_undos = 0;
    free(mcp_t_op(&t, "mesh_op", "{\"object\":\"Dois\",\"op\":\"bridge\",\"faces\":[0,1],\"params\":{\"cuts\":1}}", 12, 20, 10));
    CHECK(mcp_t_verts_with(mcp_t_op_mesh(&t), 2, 1) == 4, "um laco no meio da ponte");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Dois\",\"op\":\"bridge\",\"verts\":[0]}", "two edge loops");
    // grid fill: a frame of 8 quads around a square hole of 8 vertices
    free(mcp_t_tool(&t.h, "create_mesh",
                    "{\"name\":\"Aro\",\"verts\":[-1,-1,0, 0,-1,0, 1,-1,0, 1,0,0, 1,1,0, 0,1,0, -1,1,0, -1,0,0,"
                    " -2,-2,0, 0,-2,0, 2,-2,0, 2,0,0, 2,2,0, 0,2,0, -2,2,0, -2,0,0],"
                    "\"faces\":[[8,9,1,0],[9,10,2,1],[10,11,3,2],[11,12,4,3],[12,13,5,4],[13,14,6,5],[14,15,7,6],[15,8,0,7]]}",
                    NULL));
    t.obj = mcp_t_find(&t.s, "Aro");
    if (t.obj < 0) {
        CHECK(false, "o aro");
        scene_clear(&t.s);
        return;
    }
    m = mcp_t_op_mesh(&t);
    char hole[120] = "";
    for (int i = 0; i < 8; i++) snprintf(hole + strlen(hole), sizeof hole - strlen(hole), "%s%u", i ? "," : "[", mesh_find_edge(m, i, (i + 1) % 8));
    snprintf(args, sizeof args, "{\"object\":\"Aro\",\"op\":\"grid_fill\",\"edges\":%s]}", hole);
    out = mcp_t_op_undo(&t, args, 17, 28, 12);
    CHECK(mcp_t_vert_at(mcp_t_op_mesh(&t), 0, 0, 0) != UINT32_MAX && mcp_t_list(out, "created", "faces", nf, 16) == 4, "grade 2 x 2: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Aro\",\"op\":\"grid_fill\",\"verts\":[0,1]}", "border of a hole");
    scene_clear(&t.s);
}

// A fresh scene whose test object is made by this call.
static bool mcp_t_op_with(McpTOp* t, const char* tool, const char* args, const char* name) {
    if (!mcp_t_op_begin(t)) return false;
    bool e = false;
    free(mcp_t_tool(&t->h, tool, args, &e));
    t->obj = mcp_t_find(&t->s, name);
    g_mcp_undos = 0;
    CHECK(!e && t->obj >= 0, "%s %s", tool, name);
    if (!e && t->obj >= 0) return true;
    scene_clear(&t->s);
    return false;
}

// The 2 x 2 grid: a plane subdivided once.
static bool mcp_t_op_grid(McpTOp* t) {
    if (!mcp_t_op_with(t, "create_object", "{\"type\":\"plane\",\"name\":\"Plano\"}", "Plano")) return false;
    free(mcp_t_op(t, "mesh_op", "{\"object\":\"Plano\",\"op\":\"subdivide\",\"faces\":[0]}", 9, 12, 4));
    return true;
}

static McpMeshMeasure mcp_t_measure_of(McpTOp* t) {
    McpMeshMeasure x;
    memset(&x, 0, sizeof x);
    CHECK(mcp_mesh_measure(mcp_t_op_mesh(t), NULL, &x), "medida");
    return x;
}

static void test_mcp_op_dissolve_merge(void) {
    printf("MCP: mesh_op dissolve e merge_by_distance\n");
    static McpTOp t;
    // limited: a subdivided cube goes back to the cube
    if (!mcp_t_op_begin(&t)) return;
    free(mcp_t_op(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"subdivide\",\"faces\":[0,1,2,3,4,5]}", 26, 48, 24));
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":true}", NULL));
    char* out = mcp_t_op_undo(&t, "{\"object\":\"Cubo\",\"op\":\"dissolve\",\"params\":{\"domain\":\"limited\"}}", 8, 12, 6);
    McpMeshMeasure x = mcp_t_measure_of(&t);
    CHECK(fabs(x.area - 24) < 1e-4 && fabs(x.volume - 8) < 1e-4 && x.closed, "o cubo de volta: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"dissolve\"}", "params.domain");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"dissolve\",\"verts\":[0],\"params\":{\"angle\":3}}", "limited");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"dissolve\",\"params\":{\"domain\":\"limited\",\"angle\":181}}", "from 0 to 180");
    scene_clear(&t.s);
    // the four faces of the grid into one; the middle vertex goes
    if (!mcp_t_op_grid(&t)) return;
    out = mcp_t_op_undo(&t, "{\"object\":\"Plano\",\"op\":\"dissolve\",\"faces\":[0,1,2,3]}", 8, 8, 1);
    CHECK(mcp_t_vert_at(mcp_t_op_mesh(&t), 0, 0, 0) == UINT32_MAX && fabs(mcp_t_measure_of(&t).area - 4) < 1e-5, "uma face de 8: %s", out);
    free(out);
    scene_clear(&t.s);
    if (!mcp_t_op_grid(&t)) return;
    uint32_t mid = mcp_t_vert_at(mcp_t_op_mesh(&t), 0, 0, 0);
    char args[300];
    snprintf(args, sizeof args, "{\"object\":\"Plano\",\"op\":\"dissolve\",\"verts\":[%u]}", mid);
    free(mcp_t_op(&t, "mesh_op", args, 8, 8, 1));
    scene_clear(&t.s);
    if (!mcp_t_op_grid(&t)) return;
    uint32_t inner = mcp_t_edge_between(mcp_t_op_mesh(&t), v3(0, 0, 0), v3(0, 1, 0));
    snprintf(args, sizeof args, "{\"object\":\"Plano\",\"op\":\"dissolve\",\"edges\":[%u]}", inner);
    int undos = g_mcp_undos;
    bool err = false;
    out = mcp_t_tool(&t.h, "mesh_op", args, &err);
    CHECK(!err && g_mcp_undos == undos + 1 && mcp_t_op_mesh(&t)->face_count == 3 && fabs(mcp_t_measure_of(&t).area - 4) < 1e-5,
          "uma aresta de dentro: 3 faces: %s", out);
    free(out);
    scene_clear(&t.s);
    // two squares side by side with their own vertices, 1 mm apart
    if (!mcp_t_op_with(&t, "create_mesh",
                       "{\"name\":\"Dois\",\"verts\":[-1,0,0, 0,0,0, 0,1,0, -1,1,0, 0.001,0,0, 1,0,0, 1,1,0, 0.001,1,0],"
                       "\"faces\":[[0,1,2,3],[4,5,6,7]]}",
                       "Dois"))
        return;
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Dois\",\"all\":true}", NULL));
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Dois\",\"op\":\"merge_by_distance\"}", "closer than");
    out = mcp_t_op_undo(&t, "{\"object\":\"Dois\",\"op\":\"merge_by_distance\",\"params\":{\"distance\":0.01}}", 6, 7, 2);
    CHECK(strstr(out, "\"made\":2") && strstr(out, "\"stable\":{\"verts\":false"), "2 vertices a menos: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Dois\",\"op\":\"merge_by_distance\",\"params\":{\"distance\":-1}}", "from 0 to");
    scene_clear(&t.s);
}

static void test_mcp_op_spin_bisect(void) {
    printf("MCP: mesh_op spin e bisect\n");
    static McpTOp t;
    // the plane's edge at x = 1 swept a quarter turn around the Y line through (2, 0, 0)
    if (!mcp_t_op_with(&t, "create_object", "{\"type\":\"plane\",\"name\":\"Perfil\"}", "Perfil")) return;
    Mesh* m = mcp_t_op_mesh(&t);
    char args[300];
    snprintf(args, sizeof args,
             "{\"object\":\"Perfil\",\"op\":\"spin\",\"edges\":[%u],\"params\":{\"steps\":2,\"angle\":90,\"center\":[2,0,0],\"axis\":[0,1,0]}}",
             mcp_t_edge_between(m, v3(1, -1, 0), v3(1, 1, 0)));
    char* out = mcp_t_op_undo(&t, args, 8, 10, 3);
    m = mcp_t_op_mesh(&t);
    CHECK((mcp_t_vert_at(m, 2, 1, 1) != UINT32_MAX && mcp_t_vert_at(m, 2, -1, 1) != UINT32_MAX) ||
              (mcp_t_vert_at(m, 2, 1, -1) != UINT32_MAX && mcp_t_vert_at(m, 2, -1, -1) != UINT32_MAX),
          "um quarto de volta: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Perfil\",\"op\":\"spin\",\"params\":{\"axis\":[0,0,0]}}", "non zero");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Perfil\",\"op\":\"spin\",\"params\":{\"steps\":0}}", "from 1 to 1000");
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":true}", NULL));
    g_mcp_undos = 0;
    out = mcp_t_op_undo(&t, "{\"object\":\"Cubo\",\"op\":\"bisect\",\"params\":{\"co\":[0,0,0.25],\"no\":[0,0,1]}}", 12, 20, 10);
    CHECK(mcp_t_verts_with(mcp_t_op_mesh(&t), 2, 0.25f) == 4, "o corte em z = 0,25: %s", out);
    free(out);
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    free(mcp_t_tool(&t.h, "mesh_select", "{\"object\":\"Cubo\",\"all\":true}", NULL));
    g_mcp_undos = 0;
    free(mcp_t_op(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bisect\",\"params\":{\"co\":[0,0,0],\"no\":[0,0,2],\"clear_outer\":true,\"fill\":true}}",
                  8, 12, 6));
    McpMeshMeasure x = mcp_t_measure_of(&t);
    CHECK(x.closed && fabs(x.volume - 4) < 1e-4 && x.bmax.z == 0.0f && x.bmin.z == -1.0f, "meio cubo fechado: volume %g, z %g..%g", x.volume,
          x.bmin.z, x.bmax.z);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bisect\",\"params\":{\"co\":[0,0,0]}}", "needs params.co");
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"bisect\",\"params\":{\"co\":[0,0,5],\"no\":[0,0,1]}}", "changed nothing");
    scene_clear(&t.s);
}

static void test_mcp_op_normals_tris(void) {
    printf("MCP: mesh_op recalc_normals, flip, triangulate e poke\n");
    static McpTOp t;
    // a cube with its first face walked the other way
    if (!mcp_t_op_with(&t, "create_mesh",
                       "{\"name\":\"Virado\",\"verts\":[-1,-1,-1,1,-1,-1,1,1,-1,-1,1,-1,-1,-1,1,1,-1,1,1,1,1,-1,1,1],"
                       "\"faces\":[[0,1,2,3],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]}",
                       "Virado"))
        return;
    CHECK(mcp_t_measure_of(&t).flipped_edges == 4, "uma face invertida");
    char* out = mcp_t_op_undo(&t, "{\"object\":\"Virado\",\"op\":\"recalc_normals\",\"faces\":[0,1,2,3,4,5]}", 8, 12, 6);
    McpMeshMeasure x = mcp_t_measure_of(&t);
    CHECK(!x.flipped_edges && fabs(x.volume - 8) < 1e-4 && strstr(out, "\"stable\":{\"verts\":true,\"faces\":false}") && !strstr(out, "warnings"),
          "consertada, para fora: %g: %s", x.volume, out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Virado\",\"op\":\"recalc_normals\"}", "already face");
    free(mcp_t_op(&t, "mesh_op", "{\"object\":\"Virado\",\"op\":\"recalc_normals\",\"params\":{\"inside\":true}}", 8, 12, 6));
    CHECK(fabs(mcp_t_measure_of(&t).volume + 8) < 1e-4, "para dentro");
    free(mcp_t_op(&t, "mesh_op", "{\"object\":\"Virado\",\"op\":\"flip\"}", 8, 12, 6));
    CHECK(fabs(mcp_t_measure_of(&t).volume - 8) < 1e-4, "flip volta para fora");
    // flipping one face: a warning in the answer
    bool err = false;
    out = mcp_t_tool(&t.h, "mesh_op", "{\"object\":\"Virado\",\"op\":\"flip\",\"faces\":[0]}", &err);
    CHECK(!err && strstr(out, "\"warnings\":{\"flipped_edges\":4}"), "uma face so: aviso: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Virado\",\"op\":\"flip\",\"params\":{\"x\":1}}", "takes: nothing");
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    out = mcp_t_op_undo(&t, "{\"object\":\"Cubo\",\"op\":\"triangulate\",\"faces\":[0,1,2,3,4,5]}", 8, 18, 12);
    uint32_t nf[32];
    CHECK(mcp_t_list(out, "created", "faces", nf, 32) == 12 && fabs(mcp_t_measure_of(&t).volume - 8) < 1e-4, "12 triangulos novos: %s", out);
    free(out);
    mcp_t_op_refused(&t, "mesh_op", "{\"object\":\"Cubo\",\"op\":\"triangulate\"}", "changed nothing");
    scene_clear(&t.s);
    if (!mcp_t_op_begin(&t)) return;
    char args[200];
    snprintf(args, sizeof args, "{\"object\":\"Cubo\",\"op\":\"poke\",\"faces\":[%u],\"params\":{\"offset\":0.5}}",
             mcp_t_face_at(mcp_t_op_mesh(&t), 0, 0, 1));
    out = mcp_t_op_undo(&t, args, 9, 16, 9);
    CHECK(mcp_t_vert_at(mcp_t_op_mesh(&t), 0, 0, 1.5f) == 8 && mcp_t_list(out, "created", "faces", nf, 32) == 4, "a ponta em 1,5: %s", out);
    free(out);
    scene_clear(&t.s);
}

// --- A whole piece by MCP calls only: the indices come from the answers and from get_mesh, as an AI gets them -------

// The first face or edge whose "center" / ends match, read through get_mesh. UINT32_MAX when none.
static uint32_t mcp_t_ask_face(McpHost* h, float x, float y, float z) {
    bool e = false;
    char* out = mcp_t_tool(h, "get_mesh", "{\"object\":\"Peca\",\"what\":\"faces\",\"fields\":[\"center\"]}", &e);
    JsonDoc d;
    uint32_t found = UINT32_MAX;
    if (!e && mcp_t_json(out, &d)) {
        const JsonValue* list = json_get(&d.root, "center");
        for (size_t f = 0; found == UINT32_MAX && f < json_len(list); f++) {
            const JsonValue* c = json_at(list, f);
            if (fabs(json_num(json_at(c, 0), 99) - x) < 1e-4 && fabs(json_num(json_at(c, 1), 99) - y) < 1e-4 &&
                fabs(json_num(json_at(c, 2), 99) - z) < 1e-4)
                found = (uint32_t)f;
        }
        json_free(&d);
    }
    free(out);
    return found;
}

// The positions and the edges of "Peca" through get_mesh; the edges with both ends passing `want`, as "[a,b,...]".
static int mcp_t_ask_edges(McpHost* h, bool (*want)(const double* a, const double* b), char* list, size_t cap) {
    bool e1 = false, e2 = false;
    char* vt = mcp_t_tool(h, "get_mesh", "{\"object\":\"Peca\",\"what\":\"verts\"}", &e1);
    char* et = mcp_t_tool(h, "get_mesh", "{\"object\":\"Peca\",\"what\":\"edges\"}", &e2);
    JsonDoc vd, ed;
    int n = 0;
    snprintf(list, cap, "[");
    if (!e1 && !e2 && mcp_t_json(vt, &vd)) {
        if (mcp_t_json(et, &ed)) {
            const JsonValue *co = json_get(&vd.root, "co"), *ev = json_get(&ed.root, "verts");
            for (size_t k = 0; k + 1 < json_len(ev); k += 2) {
                double a[3], b[3];
                for (int i = 0; i < 3; i++) {
                    a[i] = json_num(json_at(co, 3 * (size_t)json_num(json_at(ev, k), 0) + i), 99);
                    b[i] = json_num(json_at(co, 3 * (size_t)json_num(json_at(ev, k + 1), 0) + i), 99);
                }
                if (want(a, b)) snprintf(list + strlen(list), cap - strlen(list), "%s%u", n++ ? "," : "", (unsigned)(k / 2));
            }
            json_free(&ed);
        }
        json_free(&vd);
    }
    snprintf(list + strlen(list), cap - strlen(list), "]");
    free(vt);
    free(et);
    return n;
}

// The edges up the outer corners (|x| = |y| = 1).
static bool mcp_t_corner_edge(const double* a, const double* b) {
    return fabs(fabs(a[0]) - 1) < 1e-4 && fabs(fabs(a[1]) - 1) < 1e-4 && fabs(a[0] - b[0]) < 1e-4 && fabs(a[1] - b[1]) < 1e-4;
}
static bool mcp_t_first_corner_edge(const double* a, const double* b) {
    return mcp_t_corner_edge(a, b) && a[0] > 0 && a[1] > 0 && (a[2] + b[2]) * 0.5 < 0.9;
}
// The inner rim of the cup: on top (z = 2), at 0.75.
static bool mcp_t_rim_edge(const double* a, const double* b) {
    return fabs(a[2] - 2) < 1e-4 && fabs(b[2] - 2) < 1e-4 && fabs(fabs(a[0]) - 0.75) < 1e-4 && fabs(fabs(a[1]) - 0.75) < 1e-4 &&
           fabs(fabs(b[0]) - 0.75) < 1e-4 && fabs(fabs(b[1]) - 0.75) < 1e-4;
}

static void test_mcp_op_model(void) {
    printf("MCP: uma peça inteira só por chamadas (criar, extrudar, inset, bevel, loop cut)\n");
    static McpTOp t;
    scene_init_empty(&t.s);
    t.h = mcp_t_host(&t.s, MCP_ACCESS_EDIT);
    McpTState empty = mcp_t_state(&t.s);
    g_mcp_undos = 0;
    double t0 = tl_time_seconds();
    bool e = false;
    free(mcp_t_tool(&t.h, "create_mesh",
                    "{\"name\":\"Peca\",\"verts\":[-1,-1,0, 1,-1,0, 1,1,0, -1,1,0, -1,-1,1, 1,-1,1, 1,1,1, -1,1,1],"
                    "\"faces\":[[0,3,2,1],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]}",
                    &e));
    t.obj = mcp_t_find(&t.s, "Peca");
    CHECK(!e && t.obj >= 0, "a caixa");
    if (t.obj < 0) {
        mcp_t_state_free(&empty);
        scene_clear(&t.s);
        return;
    }
    char args[600], list[300];
    uint32_t sel[16];
    // the top goes up 1 m; the answer says which face is the new top
    snprintf(args, sizeof args, "{\"object\":\"Peca\",\"op\":\"extrude\",\"faces\":[%u],\"params\":{\"offset\":1}}", mcp_t_ask_face(&t.h, 0, 0, 1));
    char* out = mcp_t_op(&t, "mesh_op", args, 12, 20, 10);
    int n = mcp_t_list(out, "selected", "faces", sel, 16);
    CHECK(n == 1, "a tampa na resposta: %s", out);
    free(out);
    uint32_t top = n == 1 ? sel[0] : 0;
    snprintf(args, sizeof args, "{\"object\":\"Peca\",\"op\":\"inset\",\"faces\":[%u],\"params\":{\"thickness\":0.25}}", top);
    out = mcp_t_op(&t, "mesh_op", args, 16, 28, 14);
    n = mcp_t_list(out, "selected", "faces", sel, 16);
    free(out);
    top = n == 1 ? sel[0] : 0;
    // the inside goes down: a cup
    snprintf(args, sizeof args, "{\"object\":\"Peca\",\"op\":\"extrude\",\"faces\":[%u],\"params\":{\"offset\":-1.5}}", top);
    free(mcp_t_op(&t, "mesh_op", args, 20, 36, 18));
    CHECK(mcp_t_ask_face(&t.h, 0, 0, 0.5f) != UINT32_MAX, "o fundo do copo em z = 0,5");
    // a loop around the lower part
    n = mcp_t_ask_edges(&t.h, mcp_t_first_corner_edge, list, sizeof list);
    CHECK(n == 1, "uma quina de baixo: %d", n);
    list[strlen(list) - 1] = '\0';
    snprintf(args, sizeof args, "{\"object\":\"Peca\",\"op\":\"loopcut\",\"params\":{\"edge\":%s}}", list + 1);
    free(mcp_t_op(&t, "mesh_op", args, 24, 44, 22));
    // the outer corners, top to bottom, chamfered (and only them)
    n = mcp_t_ask_edges(&t.h, mcp_t_corner_edge, list, sizeof list);
    CHECK(n == 12, "12 arestas de quina (%d): %s", n, list);
    snprintf(args, sizeof args, "{\"object\":\"Peca\",\"op\":\"bevel\",\"edges\":%s,\"params\":{\"offset\":0.2}}", list);
    free(mcp_t_op(&t, "mesh_op", args, 44, 80, 38));
    // each top corner also has the inset's diagonal, so the bevel ends there in a triangle
    CHECK(mcp_t_vert_at(mcp_t_op_mesh(&t), 0.8f, 1, 0) != UINT32_MAX && mcp_t_vert_at(mcp_t_op_mesh(&t), 1, 0.8f, 0.5f) != UINT32_MAX &&
              mcp_t_vert_at(mcp_t_op_mesh(&t), 1, 1, 1) == UINT32_MAX && mcp_t_vert_at(mcp_t_op_mesh(&t), 0.75f, 0.75f, 2) != UINT32_MAX,
          "as quinas chanfradas a 0,2 e a boca intacta");
    // the rim marked sharp
    n = mcp_t_ask_edges(&t.h, mcp_t_rim_edge, list, sizeof list);
    CHECK(n == 4, "4 arestas na boca (%d)", n);
    snprintf(args, sizeof args, "{\"object\":\"Peca\",\"sharp\":{\"edges\":%s}}", list);
    free(mcp_t_op(&t, "set_mesh_data", args, 44, 80, 38));
    CHECK(mesh_sharp_count(mcp_t_op_mesh(&t)) == 4, "4 vivas");
    double dt = tl_time_seconds() - t0;
    out = mcp_t_tool(&t.h, "measure", "{\"object\":\"Peca\"}", &e);
    // box 2 x 2 x 2, less the 1.5^3 cavity, less four corner prisms of 0.02 x 2
    CHECK(!e && strstr(out, "\"volume\":4.465,") && strstr(out, "\"closed\":true") && strstr(out, "\"flipped_edges\":0") &&
              strstr(out, "\"nonmanifold_edges\":0") && strstr(out, "\"degenerate_faces\":0") && strstr(out, "\"size\":[2,2,2]"),
          "o volume exato, fechada: %s", out);
    free(out);
    CHECK(g_mcp_undos == 7, "7 chamadas que mudam, 7 passos (%d)", g_mcp_undos);
    printf("    (a peça por 7 chamadas MCP, com as leituras, em %.3f s)\n", dt);
    CHECK(dt < 5.0, "rapido: %.3f s", dt);
    mcp_t_state_restore(&t.s, &empty);
    CHECK(t.s.object_count == 0, "desfazer tudo deixa a cena vazia");
    mcp_t_state_free(&empty);
    scene_clear(&t.s);
}

static void test_mcp_meshop_all(void) {
    test_mcp_mesh_select();
    test_mcp_op_extrude();
    test_mcp_op_individual_inset();
    test_mcp_op_delete_atomic();
    test_mcp_op_bevel();
    test_mcp_op_loopcut_subdivide();
    test_mcp_op_bridge_fill();
    test_mcp_op_dissolve_merge();
    test_mcp_op_spin_bisect();
    test_mcp_op_normals_tris();
    test_mcp_op_model();
}

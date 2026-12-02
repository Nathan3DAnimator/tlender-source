// MCP tests of the rig tools (tlender_tests mcp-rig). Included by test_core.c after test_mcp.c, test_mcp_mesh.c
// (mcp_t_cube_object) and test_mcp_view.c (mcp_t_has, mcp_t_view_refused).
#include "mcp_rig.h"
#include "mcp_tool_util.h"
#include "skin_layers.h"

static const Bone* mcp_t_bone(const Armature* a, const char* name) {
    for (int i = 0; i < a->bone_count; i++)
        if (strcmp(a->bones[i].name, name) == 0) return &a->bones[i];
    return NULL;
}

static bool mcp_t_at(vec3 a, float x, float y, float z) { return a.x == x && a.y == y && a.z == z; }

// The bone `name` is exactly there: head, tail, roll (radians, within 1e-6), parent ("" root) and connected.
static void mcp_t_bone_is(const Armature* a, const char* name, vec3 head, vec3 tail, float roll, const char* parent, bool connected) {
    const Bone* b = mcp_t_bone(a, name);
    if (!b) {
        CHECK(false, "o osso %s existe", name);
        return;
    }
    const char* p = b->parent >= 0 && b->parent < a->bone_count ? a->bones[b->parent].name : "";
    CHECK(mcp_t_at(b->head, head.x, head.y, head.z) && mcp_t_at(b->tail, tail.x, tail.y, tail.z) && fabsf(b->roll - roll) < 1e-6f &&
              strcmp(p, parent) == 0 && b->connected == connected,
          "%s: cabeça %g,%g,%g cauda %g,%g,%g roll %g pai \"%s\" ligado %d", name, b->head.x, b->head.y, b->head.z, b->tail.x, b->tail.y,
          b->tail.z, b->roll, p, b->connected);
}

// The call is refused with `words`; the armature (its bone bytes), the objects and the undo history stay as they were.
static void mcp_t_bones_refused(McpHost* h, int ai, const char* args, const char* words) {
    Scene* s = h->scene;
    const Armature* a = &s->armatures[ai];
    int count = a->bone_count, objects = s->object_count, steps = g_mcp_undos;
    uint32_t revision = a->revision;
    size_t bytes = sizeof(Bone) * (size_t)count;
    Bone* before = malloc(bytes ? bytes : 1);
    if (!before) return;
    memcpy(before, a->bones, bytes);
    mcp_t_view_refused(h, "create_bones", args, words);
    a = &s->armatures[ai];
    CHECK(a->bone_count == count && a->revision == revision && !memcmp(before, a->bones, bytes) && s->object_count == objects &&
              g_mcp_undos == steps,
          "recusada não muda nada nem faz passo: %s", args);
    free(before);
}

static void test_mcp_create_bones(void) {
    printf("MCP: create_bones (cadeia fora de ordem, edição, recusas, desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    g_mcp_undos = 0;
    // three bones, the children first
    mcp_t_has(&h, "cadeia fora de ordem", "create_bones",
              "{\"armature\":\"Rig\",\"create\":true,\"location\":[1,2,3],\"bones\":["
              "{\"name\":\"mao\",\"head\":[0,0,2],\"tail\":[0,0,2.5],\"parent\":\"antebraco\",\"connected\":true},"
              "{\"name\":\"antebraco\",\"head\":[0,0,1],\"tail\":[0,0,2],\"parent\":\"braco\",\"connected\":true,\"roll\":90},"
              "{\"name\":\"braco\",\"head\":[0,0,0],\"tail\":[0,0,1],\"deform\":false}]}",
              (const char* const[]){ "\"armature\":\"Rig\"", "\"total\":3", "\"name\":\"mao\"", "\"parent\":\"antebraco\"", "\"length\":0.5",
                                     "\"bound_meshes\":[]", NULL });
    int obj = mcp_t_find(&s, "Rig");
    CHECK(obj >= 0 && s.objects[obj].type == OBJ_ARMATURE && mcp_t_at(s.objects[obj].loc, 1, 2, 3) && g_mcp_undos == 1,
          "o armature criado, 1 passo (%d)", g_mcp_undos);
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    int ai = s.objects[obj].armature;
    Armature* a = &s.armatures[ai];
    CHECK(a->bone_count == 3, "só os três (o osso padrão sai): %d", a->bone_count);
    mcp_t_bone_is(a, "braco", v3(0, 0, 0), v3(0, 0, 1), 0, "", false);
    mcp_t_bone_is(a, "antebraco", v3(0, 0, 1), v3(0, 0, 2), TL_PI * 0.5f, "braco", true);
    mcp_t_bone_is(a, "mao", v3(0, 0, 2), v3(0, 0, 2.5f), 0, "antebraco", true);
    const Bone* up = mcp_t_bone(a, "braco");
    CHECK(up && !up->deform && up->length == 1.0f && mcp_t_bone(a, "mao") && mcp_t_bone(a, "mao")->deform, "deform e comprimento avaliado");

    // reading, in the read only access, in pages
    h.access = MCP_ACCESS_READ;
    mcp_t_has(&h, "get_bones", "get_bones", "{\"armature\":\"Rig\"}",
              (const char* const[]){ "\"space\":\"armature\"", "\"total\":3", "\"name\":\"antebraco\"", "\"head\":[0,0,1]", "\"tail\":[0,0,2]",
                                     "\"roll\":90", "\"connected\":true", "\"deform\":false", "\"posed_tail\":[0,0,2.5]",
                                     "\"rotation\":[1,0,0,0]", "\"next\":null", NULL });
    mcp_t_has(&h, "no mundo", "get_bones", "{\"armature\":\"Rig\",\"space\":\"world\"}",
              (const char* const[]){ "\"space\":\"world\"", "\"head\":[1,2,4]", "\"posed_tail\":[1,2,5.5]", NULL });
    mcp_t_has(&h, "primeira página", "get_bones", "{\"armature\":\"Rig\",\"count\":2}", (const char* const[]){ "\"next\":2", NULL });
    mcp_t_has(&h, "última página", "get_bones", "{\"armature\":\"Rig\",\"start\":2,\"count\":2}",
              (const char* const[]){ "\"next\":null", "\"index\":2", NULL });
    mcp_t_view_refused(&h, "create_bones", "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"roll\":1}]}", "read only");
    mcp_t_view_refused(&h, "get_bones", "{\"armature\":\"Nada\"}", "no object named");
    mcp_t_view_refused(&h, "get_bones", "{\"armature\":\"Rig\",\"start\":-1}", "\"start\"");
    mcp_t_view_refused(&h, "get_bones", "{\"armature\":\"Rig\",\"space\":\"mundo\"}", "world");
    h.access = MCP_ACCESS_EDIT;
    CHECK(g_mcp_undos == 1, "ler não é passo: %d", g_mcp_undos);

    // only the tail: the connected child's head follows (Edit Mode's), the rest stays; then undo (app.c: armature_copy)
    Armature before;
    CHECK(armature_copy(&before, a), "cópia do desfazer");
    mcp_t_has(&h, "só a cauda", "create_bones", "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"tail\":[0.25,0,1.5]}]}",
              (const char* const[]){ "\"total\":3", NULL });
    a = &s.armatures[ai];
    CHECK(g_mcp_undos == 2, "1 passo (%d)", g_mcp_undos);
    mcp_t_bone_is(a, "braco", v3(0, 0, 0), v3(0.25f, 0, 1.5f), 0, "", false);
    mcp_t_bone_is(a, "antebraco", v3(0.25f, 0, 1.5f), v3(0, 0, 2), TL_PI * 0.5f, "braco", true);
    mcp_t_bone_is(a, "mao", v3(0, 0, 2), v3(0, 0, 2.5f), 0, "antebraco", true);
    CHECK(!mcp_t_bone(a, "braco")->deform, "o que não foi dado fica");
    armature_free(a);
    CHECK(armature_copy(a, &before), "desfeito");
    armature_free(&before);
    mcp_t_bone_is(a, "braco", v3(0, 0, 0), v3(0, 0, 1), 0, "", false);
    mcp_t_bone_is(a, "antebraco", v3(0, 0, 1), v3(0, 0, 2), TL_PI * 0.5f, "braco", true);

    // refusals: nothing changes, no step, and the message says how to fix it
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"parent\":\"mao\"}]}", "cycle");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"parent\":\"braco\"}]}", "cycle");
    mcp_t_bones_refused(&h, ai,
                        "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"x\",\"head\":[0,0,0],\"tail\":[0,0,1],\"parent\":\"y\"},"
                        "{\"name\":\"y\",\"head\":[0,0,0],\"tail\":[0,0,1],\"parent\":\"x\"}]}",
                        "cycle");
    mcp_t_bones_refused(&h, ai,
                        "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"ok\",\"head\":[0,0,0],\"tail\":[0,0,1]},"
                        "{\"name\":\"curto\",\"head\":[1,1,1],\"tail\":[1,1,1.00001]}]}",
                        "bones[1] \"curto\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"tail\":[0,0,2]}]}", "long");
    // moving the parent's tail onto the connected child's tail leaves the child (not in the list) with no length
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"tail\":[0,0,2]}]}", "\"antebraco\"");
    mcp_t_bones_refused(&h, ai,
                        "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"dedo\",\"head\":[0,0,2.53],\"tail\":[0,0,3],\"parent\":\"mao\","
                        "\"connected\":true}]}",
                        "is connected but its head is 0.03 m from \"mao\"'s tail");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"head\":[0,0,2.2]}]}", "connected:false");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"connected\":true}]}", "needs a parent");
    mcp_t_bones_refused(&h, ai,
                        "{\"armature\":\"Rig\",\"remove\":[\"antebraco\"],\"bones\":[{\"name\":\"mao\",\"parent\":\"antebraco\"}]}",
                        "is in \"remove\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"remove\":[\"mao\"],\"bones\":[{\"name\":\"mao\",\"roll\":3}]}", "is in \"remove\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"remove\":[\"pe\"]}", "\"pe\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"parent\":\"pe\"}]}", "\"pe\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"roll\":1},{\"name\":\"mao\",\"roll\":2}]}",
                        "repeats the name \"mao\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"novo\",\"head\":[0,0,0]}]}", "head and tail");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"tial\":[0,0,3]}]}", "\"tial\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"tail\":[0,3]}]}", "bones[0].tail");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"tail\":[0,0,1e30]}]}", "bones[0].tail");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"\",\"roll\":1}]}", "bones[0].name");
    mcp_t_bones_refused(&h, ai,
                        "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"0123456789012345678901234567890123456789012345678901234567890123\","
                        "\"head\":[0,0,0],\"tail\":[0,0,1]}]}",
                        "63");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\"}", "\"bones\"");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Outro\",\"bones\":[{\"name\":\"a\",\"head\":[0,0,0],\"tail\":[0,0,1]}]}", "create");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Novo\",\"create\":true,\"bones\":[{\"name\":\"a\",\"head\":[0,0,0],\"tail\":[0,0,0]}]}",
                        "long");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Rig\",\"location\":[0,0,0],\"bones\":[{\"name\":\"mao\",\"roll\":1}]}", "location");
    CHECK(mcp_t_cube_object(&h) >= 0, "o cubo");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Cubo\",\"create\":true,\"bones\":[{\"name\":\"a\",\"head\":[0,0,0],\"tail\":[0,0,1]}]}",
                        "not an armature");

    // the chain turned over in one call (each new parent was a child before)
    g_mcp_undos = 0;
    mcp_t_has(&h, "cadeia invertida", "create_bones",
              "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"braco\",\"parent\":\"antebraco\"},"
              "{\"name\":\"antebraco\",\"parent\":\"mao\",\"connected\":false},{\"name\":\"mao\",\"parent\":null}]}",
              (const char* const[]){ "\"total\":3", NULL });
    a = &s.armatures[ai];
    mcp_t_bone_is(a, "mao", v3(0, 0, 2), v3(0, 0, 2.5f), 0, "", false);
    mcp_t_bone_is(a, "antebraco", v3(0, 0, 1), v3(0, 0, 2), TL_PI * 0.5f, "mao", false);
    mcp_t_bone_is(a, "braco", v3(0, 0, 0), v3(0, 0, 1), 0, "antebraco", false);

    // remove: its child goes to the grandparent, loose; the person's selection stays
    int bi = armature_find_bone(a, "braco"), mi = armature_find_bone(a, "mao");
    for (int i = 0; i < a->bone_count; i++) a->bones[i].select = i == mi;
    a->active = bi;
    mcp_t_has(&h, "remover o do meio", "create_bones", "{\"armature\":\"Rig\",\"remove\":[\"antebraco\"]}",
              (const char* const[]){ "\"total\":2", "\"removed\":1", NULL });
    a = &s.armatures[ai];
    mcp_t_bone_is(a, "braco", v3(0, 0, 0), v3(0, 0, 1), 0, "mao", false);
    CHECK(a->bone_count == 2 && mcp_t_bone(a, "mao")->select && !mcp_t_bone(a, "braco")->select &&
              a->active == armature_find_bone(a, "braco") && g_mcp_undos == 2,
          "seleção e ativo da pessoa, %d passos", g_mcp_undos);

    // the names exactly as given, even where the program's own "new bone" would rename them
    mcp_t_has(&h, "nomes exatos", "create_bones",
              "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"perna.001\",\"head\":[1,0,0],\"tail\":[1,0,1]},"
              "{\"name\":\"012345678901234567890123456789012345678901234567890123456789012\",\"head\":[2,0,0],\"tail\":[2,0,1]}]}",
              (const char* const[]){ "\"total\":4", "\"perna.001\"", NULL });
    a = &s.armatures[ai];
    CHECK(mcp_t_bone(a, "perna.001") && mcp_t_bone(a, "012345678901234567890123456789012345678901234567890123456789012"),
          "os dois nomes ficaram como vieram");

    // a skinned mesh is listed
    int cube = mcp_t_find(&s, "Cubo");
    obj = mcp_t_find(&s, "Rig");
    s.objects[cube].deform_modifier = true;
    s.objects[cube].deform_armature = obj;
    mcp_t_has(&h, "malha presa", "create_bones", "{\"armature\":\"Rig\",\"bones\":[{\"name\":\"mao\",\"roll\":-45}]}",
              (const char* const[]){ "\"bound_meshes\":[\"Cubo\"]", NULL });
    scene_clear(&s);
}

static void test_mcp_bones_world(void) {
    printf("MCP: create_bones no espaço do mundo e 1000 ossos\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    g_mcp_undos = 0;
    mcp_t_has(&h, "criado em coordenadas do mundo", "create_bones",
              "{\"armature\":\"W\",\"create\":true,\"location\":[10,0,0],\"space\":\"world\",\"bones\":["
              "{\"name\":\"a\",\"head\":[10,0,0],\"tail\":[10,0,2]}]}",
              (const char* const[]){ "\"total\":1", NULL });
    int obj = mcp_t_find(&s, "W");
    CHECK(obj >= 0, "o armature");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    mcp_t_bone_is(&s.armatures[s.objects[obj].armature], "a", v3(0, 0, 0), v3(0, 0, 2), 0, "", false);
    s.objects[obj].scale = v3(2, 2, 2);
    mcp_t_has(&h, "editado no mundo, com escala", "create_bones",
              "{\"armature\":\"W\",\"space\":\"world\",\"bones\":[{\"name\":\"a\",\"tail\":[14,0,2]}]}",
              (const char* const[]){ "\"length\":2.23607", NULL });
    mcp_t_bone_is(&s.armatures[s.objects[obj].armature], "a", v3(0, 0, 0), v3(2, 0, 1), 0, "", false);

    // 1000 bones in a chain, the last one first, with names that end in a number
    size_t cap = 200000, len = 0;
    char* args = malloc(cap);
    if (!args) {
        scene_clear(&s);
        return;
    }
    len = (size_t)snprintf(args, cap, "{\"armature\":\"Longo\",\"create\":true,\"bones\":[");
    for (int i = 999; i >= 0; i--) {
        char parent[80] = "";
        if (i) snprintf(parent, sizeof parent, ",\"parent\":\"osso.%03d\",\"connected\":true", i - 1);
        len += (size_t)snprintf(args + len, cap - len, "{\"name\":\"osso.%03d\",\"head\":[0,0,%d],\"tail\":[0,0,%d]%s}%s", i, i, i + 1, parent,
                                i ? "," : "]}");
    }
    // The best of up to 12 runs: on a busy machine the rig's evaluation (tl_parallel_for) can wait seconds for a worker
    // the system took off the CPU; the cost of the call itself shows in any quiet run.
    bool e = false;
    char* t = NULL;
    double took = 1e9;
    for (int run = 0; run < 12 && !(took < 0.2) && !e; run++) {
        scene_clear(&s);
        scene_init_empty(&s);
        free(t);
        g_mcp_undos = 0;
        double t0 = tl_time_seconds();
        t = mcp_t_tool_big(&h, "create_bones", args, &e);
        double one = tl_time_seconds() - t0;
        if (one < took) took = one;
    }
    printf("  1000 ossos: %.3f s\n", took);
    obj = mcp_t_find(&s, "Longo");
    CHECK(!e && obj >= 0 && g_mcp_undos == 1 && took < 0.2, "1000 ossos, 1 passo, %.3f s: %.200s", took, t);
    if (obj >= 0) {
        const Armature* a = &s.armatures[s.objects[obj].armature];
        int last = armature_find_bone(a, "osso.999");
        CHECK(a->bone_count == 1000 && last >= 0 && a->bones[last].connected && a->bones[last].parent >= 0 &&
                  strcmp(a->bones[a->bones[last].parent].name, "osso.998") == 0,
              "a cadeia: %d ossos", a->bone_count);
    }
    free(t);
    free(args);
    scene_clear(&s);
}

// --- bind_mesh ------------------------------------------------------------------------------------------------------

#define MCP_T_CYL_R 0.2f
#define MCP_T_BIND_BONES                                                                                       \
    "{\"armature\":\"Rig\",\"create\":true,\"location\":[1,0,0],\"bones\":["                                   \
    "{\"name\":\"baixo\",\"head\":[0,0,0],\"tail\":[0,0,1]},"                                                  \
    "{\"name\":\"cima\",\"head\":[0,0,1],\"tail\":[0,0,2],\"parent\":\"baixo\",\"connected\":true}]}"

// create_mesh of an open tube along Z from 0 to 2: nu around, `rings` rings.
static bool mcp_t_cylinder(McpHost* h, const char* name, uint32_t nu, uint32_t rings) {
    size_t cap = (size_t)nu * rings * 90 + 256, len = 0;
    char* a = malloc(cap);
    if (!a) return false;
    len += (size_t)snprintf(a + len, cap - len, "{\"name\":\"%s\",\"location\":[1,0,0],\"verts\":[", name);
    for (uint32_t k = 0; k < rings; k++)
        for (uint32_t i = 0; i < nu; i++) {
            float t = 2.0f * TL_PI * (float)i / (float)nu;
            len += (size_t)snprintf(a + len, cap - len, "%s%.6g,%.6g,%.6g", i + k ? "," : "", MCP_T_CYL_R * cosf(t),
                                    MCP_T_CYL_R * sinf(t), 2.0f * (float)k / (float)(rings - 1));
        }
    len += (size_t)snprintf(a + len, cap - len, "],\"faces\":[");
    for (uint32_t k = 0; k + 1 < rings; k++)
        for (uint32_t i = 0; i < nu; i++) {
            uint32_t j = (i + 1) % nu;
            len += (size_t)snprintf(a + len, cap - len, "%s[%u,%u,%u,%u]", i + k ? "," : "", k * nu + i, k * nu + j, (k + 1) * nu + j,
                                    (k + 1) * nu + i);
        }
    snprintf(a + len, cap - len, "]}");
    bool e = false;
    char* t = mcp_t_tool_big(h, "create_mesh", a, &e);
    CHECK(!e, "o cilindro %s: %.300s", name, t);
    free(t);
    free(a);
    return !e;
}

// Nothing of a binding is on the mesh object.
static bool mcp_t_unbound(const Scene* s, int obj) {
    const Object* o = &s->objects[obj];
    return o->parent < 0 && !o->deform_modifier && s->meshes[o->mesh].vgroup_count == 0;
}

static bool mcp_t_same_matrix(mat4 a, mat4 b) {
    bool same = true;
    for (int k = 0; k < 16; k++) same &= fabsf(((const float*)&a)[k] - ((const float*)&b)[k]) < 1e-5f;
    return same;
}

// Starts a call that stays pending; false when it answered at once (the text is printed).
static bool mcp_t_start(McpHost* h, const char* tool, const char* args) {
    char body[600];
    snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s}}",
             tool, args);
    McpHttpReq r = mcp_t_req("POST", NULL, body);
    McpAnswer a;
    memset(&a, 0, sizeof a);
    int st = mcp_handle(h, &r, &a);
    if (st != MCP_PENDING) {
        printf("    (%s respondeu na hora: %.300s)\n", tool, a.body ? a.body : "");
        free(a.body);
    }
    return st == MCP_PENDING;
}

// Resumes the pending call to its answer; the JSON-RPC body (malloc'd).
static char* mcp_t_finish(McpHost* h) {
    McpAnswer a;
    memset(&a, 0, sizeof a);
    double t0 = tl_time_seconds();
    while (mcp_pending() && mcp_resume(h, &a) == MCP_PENDING) {
        if (tl_time_seconds() - t0 > 90.0) {
            mcp_cancel_pending();
            break;
        }
        tl_sleep_seconds(0.001);
    }
    return a.body ? a.body : calloc(1, 1);
}

static void test_mcp_bind_auto(void) {
    printf("MCP: bind_mesh auto (cilindro e 2 ossos: pesos, pose, desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    const uint32_t nu = 24, rings = 41;
    bool e = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_BIND_BONES, &e));
    bool made = mcp_t_cylinder(&h, "Tubo", nu, rings);
    int obj = mcp_t_find(&s, "Tubo"), arm = mcp_t_find(&s, "Rig");
    CHECK(!e && made && obj >= 0 && arm >= 0, "o tubo e o armature");
    if (!made || obj < 0 || arm < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    McpTState before = mcp_t_state(&s);
    mat4 world = object_matrix(&s.objects[obj]);
    g_mcp_undos = 0;
    mcp_t_has(&h, "auto (o padrão)", "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}",
              (const char* const[]){ "\"weights\":\"auto\"", "\"groups\":2", "\"unweighted_verts\":0", "\"outcome\":\"ok\"", NULL });
    const Mesh* m = &s.meshes[mi];
    const Object* o = &s.objects[obj];
    CHECK(g_mcp_undos == 1, "1 passo (%d)", g_mcp_undos);
    CHECK(o->parent == arm && o->parent_type == PARENT_OBJECT && o->deform_modifier && o->deform_armature == arm, "filho e modificador");
    CHECK(mcp_t_same_matrix(object_matrix(o), world), "a malha ficou onde estava");
    int low = mesh_vgroup_find(m, "baixo"), up = mesh_vgroup_find(m, "cima");
    CHECK(low >= 0 && up >= 0 && m->vgroup_count == 2, "os dois grupos (%d)", m->vgroup_count);
    float worst = 0.0f, low_min = 1.0f, up_min = 1.0f;
    for (uint32_t i = 0; low >= 0 && up >= 0 && i < m->vert_count; i++) {
        float a = mesh_weight(m, low, i), b = mesh_weight(m, up, i), z = m->co[i].z;
        if (fabsf(a + b - 1.0f) > worst) worst = fabsf(a + b - 1.0f);
        if (z < 0.5f && a < low_min) low_min = a;
        if (z > 1.5f && b < up_min) up_min = b;
    }
    CHECK(low >= 0 && up >= 0 && worst < 1e-4f, "os pesos somam 1 (pior desvio %g)", worst);
    CHECK(low >= 0 && up >= 0 && low_min > 0.95f && up_min > 0.95f, "cada metade segue o seu osso: baixo %g, cima %g", low_min, up_min);

    // posed: the top ring goes with the upper bone, the bottom ring stays
    Armature* a = &s.armatures[s.objects[arm].armature];
    int bi = armature_find_bone(a, "cima");
    if (bi >= 0 && m->vert_count == nu * rings) {
        a->bones[bi].quat[0] = a->bones[bi].quat[1] = sqrtf(0.5f); // 90 degrees about the bone's own X
        a->bones[bi].quat[2] = a->bones[bi].quat[3] = 0.0f;
        armature_update(a);
        scene_evaluate(&s, -1);
        const Mesh* posed = object_eval_mesh(&s, &s.objects[obj]);
        CHECK(posed && posed->vert_count == m->vert_count, "a malha deformada");
        if (posed && posed->vert_count == m->vert_count) {
            float top = 1e9f, bottom = 0.0f;
            for (uint32_t i = 0; i < nu; i++) {
                uint32_t t = (rings - 1) * nu + i;
                float d = v3_len(v3_sub(posed->co[t], m->co[t])), b = v3_len(v3_sub(posed->co[i], m->co[i]));
                if (d < top) top = d;
                if (b > bottom) bottom = b;
            }
            CHECK(top > 0.9f && bottom < 0.01f, "na pose o topo anda (%g) e a base fica (%g)", top, bottom);
        }
        a->bones[bi].quat[0] = 1.0f;
        a->bones[bi].quat[1] = 0.0f;
        armature_update(a);
    }

    // undo (app.c: the objects and a MeshSnap per mesh)
    mcp_t_state_restore(&s, &before);
    scene_update_world(&s);
    CHECK(mcp_t_unbound(&s, obj), "desfazer tira parentesco, modificador e grupos (%d grupos)", s.meshes[mi].vgroup_count);

    // a mesh that had another parent stays where it is
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"Pai\",\"location\":[0,3,0]}", &e));
    int dad = mcp_t_find(&s, "Pai");
    CHECK(dad >= 0 && scene_set_parent(&s, obj, dad, PARENT_OBJECT, NULL, PARENT_SET_NO_INVERSE), "o pai antigo");
    world = object_matrix(&s.objects[obj]);
    mcp_t_has(&h, "com outro pai", "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"empty\"}",
              (const char* const[]){ "\"groups\":2", "\"unweighted_verts\":984", NULL });
    CHECK(mcp_t_same_matrix(object_matrix(&s.objects[obj]), world) && s.objects[obj].parent == arm, "ficou onde estava, filho do armature");
    mcp_t_state_free(&before);
    scene_clear(&s);
}

static void test_mcp_bind_other(void) {
    printf("MCP: bind_mesh envelope, empty, keep e recusas\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_bones",
                    "{\"armature\":\"Rig\",\"create\":true,\"location\":[1,0,0],\"bones\":["
                    "{\"name\":\"baixo\",\"head\":[0,0,0],\"tail\":[0,0,1]}]}",
                    &e));
    bool made = mcp_t_cylinder(&h, "Tubo", 8, 9);
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"Vazio\"}", &e));
    int obj = mcp_t_find(&s, "Tubo"), arm = mcp_t_find(&s, "Rig");
    CHECK(made && obj >= 0 && arm >= 0, "os objetos");
    if (!made || obj < 0 || arm < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    g_mcp_undos = 0;
    mcp_t_view_refused(&h, "bind_mesh", "{\"armature\":\"Rig\"}", "mesh");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\"}", "armature");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Rig\",\"armature\":\"Rig\"}", "mesh tools take MESH objects");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Vazio\"}", "not an armature");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"heat\"}", "auto, envelope, empty or keep");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"time_limit\":901}", "time_limit");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"keep\"}", "no vertex group");
    s.armatures[s.objects[arm].armature].bones[0].deform = false;
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}", "deform:true");
    s.armatures[s.objects[arm].armature].bones[0].deform = true;
    CHECK(scene_set_parent(&s, arm, obj, PARENT_OBJECT, NULL, PARENT_SET_OBJECT), "o armature filho da malha");
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}", "cycle");
    scene_clear_parent(&s, arm, true);
    s.objects[obj].scale = v3(0, 1, 1);
    scene_update_world(&s);
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}", "scale");
    s.objects[obj].scale = v3(1, 1, 1);
    scene_update_world(&s);
    h.access = MCP_ACCESS_READ;
    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}", "read only");
    h.access = MCP_ACCESS_EDIT;
    CHECK(mcp_t_unbound(&s, obj) && !g_mcp_undos && !mcp_pending(), "nenhuma recusa escreve");

    mcp_t_has(&h, "empty", "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"empty\"}",
              (const char* const[]){ "\"weights\":\"empty\"", "\"groups\":1", "\"unweighted_verts\":72", "\"outcome\":\"ok\"", NULL });
    CHECK(s.objects[obj].parent == arm && s.objects[obj].deform_modifier && s.meshes[mi].vgroup_count == 1 && g_mcp_undos == 1,
          "empty: ligado, 1 passo");
    mesh_set_weight(&s.meshes[mi], 0, 0, 0.25f);
    mcp_t_has(&h, "keep", "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"keep\"}",
              (const char* const[]){ "\"groups\":1", "\"unweighted_verts\":71", "\"warnings\"", NULL });
    CHECK(mesh_weight(&s.meshes[mi], 0, 0) == 0.25f, "keep não mexe nos pesos");
    mcp_t_has(&h, "envelope", "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"envelope\"}",
              (const char* const[]){ "\"weights\":\"envelope\"", "\"groups\":1", "\"outcome\":\"ok\"", NULL });
    CHECK(mesh_weight(&s.meshes[mi], 0, 0) > 0.5f && g_mcp_undos == 3, "envelope pesa o que está no osso (%g)",
          mesh_weight(&s.meshes[mi], 0, 0));
    scene_clear(&s);
}

static void test_mcp_bind_pending(void) {
    printf("MCP: bind_mesh pendente (malha mudada, objeto sumido, cancelar, tempo, modo)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_BIND_BONES, &e));
    bool made = mcp_t_cylinder(&h, "Tubo", 100, 101);
    int obj = mcp_t_find(&s, "Tubo");
    CHECK(!e && made && obj >= 0, "os objetos");
    if (!made || obj < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    const char* args = "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}";
    g_mcp_undos = 0;

    CHECK(mcp_t_start(&h, "bind_mesh", args), "fica pendente");
    CHECK(mcp_t_unbound(&s, obj), "nada escrito no primeiro quadro");
    s.meshes[mi].topo_stamp = mesh_new_topo_stamp(); // the person changed the mesh meanwhile
    char* t = mcp_t_finish(&h);
    CHECK(strstr(t, "the mesh changed while the weights were computed") && strstr(t, "\"isError\":true"), "malha mudada: %.300s", t);
    free(t);
    CHECK(mcp_t_unbound(&s, obj) && !g_mcp_undos && !mcp_pending(), "malha mudada: nada escrito, sem passo");

    CHECK(mcp_t_start(&h, "bind_mesh", args), "pendente");
    char name[TL_NAME_LEN];
    snprintf(name, sizeof name, "%s", s.objects[obj].name);
    scene_rename_object(&s, obj, "Sumiu");
    t = mcp_t_finish(&h);
    CHECK(strstr(t, "no longer") && strstr(t, "\"isError\":true"), "objeto sumido: %.300s", t);
    free(t);
    scene_rename_object(&s, obj, name);
    CHECK(mcp_t_unbound(&s, obj) && !g_mcp_undos, "objeto sumido: nada escrito");

    CHECK(mcp_t_start(&h, "bind_mesh", args), "pendente");
    double t0 = tl_time_seconds();
    mcp_cancel_pending();
    double took = tl_time_seconds() - t0;
    printf("    (cancelar: %.3f s)\n", took);
    CHECK(!mcp_pending() && mcp_t_unbound(&s, obj) && !g_mcp_undos && took < 5.0, "cancelar libera o job e não escreve nada");

    mcp_t_view_refused(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"time_limit\":1e-6}", "time_limit");
    CHECK(mcp_t_unbound(&s, obj) && !g_mcp_undos && !mcp_pending(), "tempo esgotado: nada escrito");

    // the person went to another mode while it ran
    CHECK(mcp_t_start(&h, "bind_mesh", args), "pendente");
    h.edits_ok = mcp_t_mode_edits;
    t = mcp_t_finish(&h);
    CHECK(strstr(t, "Object Mode") && strstr(t, "\"isError\":true"), "modo mudou: %.300s", t);
    free(t);
    h.edits_ok = NULL;
    CHECK(mcp_t_unbound(&s, obj) && !g_mcp_undos, "modo mudou: nada escrito");

    t0 = tl_time_seconds();
    char* ok = mcp_t_tool(&h, "bind_mesh", args, &e);
    took = tl_time_seconds() - t0;
    printf("    (bind_mesh auto, 10100 vertices: %.3f s)\n", took);
    CHECK(!e && strstr(ok, "\"unweighted_verts\":0") && took < 10.0 && g_mcp_undos == 1, "10 mil vertices em menos de 10 s: %.3f %s", took, ok);
    free(ok);
    scene_clear(&s);
}

// --- set_pose -------------------------------------------------------------------------------------------------------

#define MCP_T_POSE_NU 8u
#define MCP_T_POSE_RINGS 9u // z = 0, 0.25 ... 2; ring 4 is the joint

// The evaluated tube is where "cima" turned `deg` degrees about its own X (the armature's X) puts it: rings below the
// joint stay, rings above turn about (0, 0, 1), the joint ring (half and half) goes halfway between the two.
static float mcp_t_pose_error(Scene* s, int obj, float deg) {
    const Object* o = &s->objects[obj];
    const Mesh* rest = &s->meshes[o->mesh];
    const Mesh* m = object_eval_mesh(s, o);
    if (!m || m->vert_count != rest->vert_count || m->vert_count != MCP_T_POSE_NU * MCP_T_POSE_RINGS) return 1e9f;
    float c = cosf(deg * TL_PI / 180.0f), sn = sinf(deg * TL_PI / 180.0f), worst = 0.0f;
    for (uint32_t i = 0; i < m->vert_count; i++) {
        vec3 p = rest->co[i];
        float d = p.z - 1.0f;
        vec3 turned = v3(p.x, p.y * c - d * sn, 1.0f + p.y * sn + d * c);
        uint32_t ring = i / MCP_T_POSE_NU;
        vec3 want = ring < 4 ? p : ring > 4 ? turned : v3_scale(v3_add(p, turned), 0.5f);
        float err = v3_len(v3_sub(m->co[i], want));
        if (err > worst) worst = err;
    }
    return worst;
}

// The call is refused with `words`; the pose, the keys and the undo history stay as they were.
static void mcp_t_pose_refused(McpHost* h, int arm, const char* args, const char* words) {
    Scene* s = h->scene;
    const Armature* a = &s->armatures[s->objects[arm].armature];
    size_t bytes = sizeof(Bone) * (size_t)a->bone_count;
    Bone* before = malloc(bytes ? bytes : 1);
    if (!before) return;
    memcpy(before, a->bones, bytes);
    int steps = g_mcp_undos, ai = s->objects[arm].layer_action[0];
    const Action* act = scene_action_c(s, ai);
    uint32_t revision = act ? act->revision : 0;
    mcp_t_view_refused(h, "set_pose", args, words);
    a = &s->armatures[s->objects[arm].armature];
    act = scene_action_c(s, s->objects[arm].layer_action[0]);
    CHECK(!memcmp(before, a->bones, bytes) && g_mcp_undos == steps && s->objects[arm].layer_action[0] == ai &&
              (act ? act->revision : 0) == revision,
          "recusada não muda nada nem faz passo: %s", args);
    free(before);
}

static void test_mcp_set_pose(void) {
    printf("MCP: set_pose (vértices exatos, chaves, render_view num quadro, desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false, e2 = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_BIND_BONES, &e));
    bool made = mcp_t_cylinder(&h, "Tubo", MCP_T_POSE_NU, MCP_T_POSE_RINGS);
    free(mcp_t_tool(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"empty\"}", &e2));
    int obj = mcp_t_find(&s, "Tubo"), arm = mcp_t_find(&s, "Rig");
    CHECK(!e && !e2 && made && obj >= 0 && arm >= 0, "o tubo preso ao armature");
    if (!made || obj < 0 || arm < 0) {
        scene_clear(&s);
        return;
    }
    Mesh* m = &s.meshes[s.objects[obj].mesh];
    int low = mesh_vgroup_find(m, "baixo"), up = mesh_vgroup_find(m, "cima");
    CHECK(low >= 0 && up >= 0, "os grupos");
    if (low < 0 || up < 0) {
        scene_clear(&s);
        return;
    }
    for (uint32_t i = 0; i < m->vert_count; i++) {
        uint32_t ring = i / MCP_T_POSE_NU;
        mesh_set_weight(m, low, i, ring < 4 ? 1.0f : ring > 4 ? 0.0f : 0.5f);
        mesh_set_weight(m, up, i, ring < 4 ? 0.0f : ring > 4 ? 1.0f : 0.5f);
    }
    mesh_weights_changed(m);
    s.frame_current = 1;
    mcp_scene_refresh(&s);
    int ai = s.objects[arm].armature;
    Armature* a = &s.armatures[ai];
    int bi = armature_find_bone(a, "cima"), root = armature_find_bone(a, "baixo");
    CHECK(mcp_t_pose_error(&s, obj, 0) < 1e-5f, "no repouso: %g", mcp_t_pose_error(&s, obj, 0));
    g_mcp_undos = 0;

    // refusals
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\"}", "\"bones\"");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{}}", "\"bones\"");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":[\"cima\"]}", "{\"name\"");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"scale\":[2,2,2]},\"pe\":{\"location\":[1,0,0]}}}", "get_bones");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation\":[0,0,0,0]}}}", "zero quaternion");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation\":[90,0,0]}}}", "rotation_euler");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation\":[1,0,0,0],\"rotation_euler\":[0,0,0]}}}",
                       "not both");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rot\":[1,0,0,0]}}}", "\"rot\"");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{}}}", "location");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"location\":[1,0]}}}", "[x, y, z]");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"scale\":[1,1,1e30]}}}", "[x, y, z]");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":[\"pe\"]}", "get_bones");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":\"tudo\"}", "\"all\"");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":\"all\",\"frame\":20}", "key");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":\"all\",\"key\":true,\"frame\":1e30}", "\"frame\"");
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":\"all\",\"key\":1}", "true or false");
    mcp_t_view_refused(&h, "set_pose", "{\"armature\":\"Tubo\",\"reset\":\"all\"}", "not an armature");
    mcp_t_view_refused(&h, "set_pose", "{\"armature\":\"Nada\",\"reset\":\"all\"}", "no object named");
    s.layers[0].lock = true;
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":\"all\",\"key\":true}", "locked");
    s.layers[0].lock = false;
    h.access = MCP_ACCESS_READ;
    mcp_t_pose_refused(&h, arm, "{\"armature\":\"Rig\",\"reset\":\"all\"}", "read only");
    h.access = MCP_ACCESS_EDIT;

    // posed without keys: the vertices exactly, the posed tail, one step, no action
    Armature before;
    CHECK(armature_copy(&before, a), "cópia do desfazer");
    mcp_t_has(&h, "girar o osso 2", "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation_euler\":[90,0,0]}}}",
              (const char* const[]){ "\"posed\":1", "\"keyed\":0", "\"locked_written\":[]", NULL });
    CHECK(g_mcp_undos == 1 && s.objects[arm].layer_action[0] < 0, "1 passo (%d), sem action", g_mcp_undos);
    CHECK(mcp_t_pose_error(&s, obj, 90) < 1e-5f, "os vértices na pose: erro %g", mcp_t_pose_error(&s, obj, 90));
    mcp_t_has(&h, "a ponta", "get_bones", "{\"armature\":\"Rig\",\"start\":1}",
              (const char* const[]){ "\"posed_head\":[0,0,1]", "\"posed_tail\":[0,-1,1]", "\"rotation\":[0.707107,0.707107,0,0]", NULL });
    mcp_t_has(&h, "a mesma pose", "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation_euler\":[90,0,0]}}}",
              (const char* const[]){ "\"posed\":1", NULL });
    CHECK(g_mcp_undos == 1, "nada mudou, nenhum passo: %d", g_mcp_undos);

    // undo (app.c: armature_copy)
    a = &s.armatures[ai];
    armature_free(a);
    CHECK(armature_copy(a, &before), "desfeito");
    armature_free(&before);
    mcp_scene_refresh(&s);
    CHECK(mcp_t_pose_error(&s, obj, 0) < 1e-5f, "desfeito volta ao repouso: %g", mcp_t_pose_error(&s, obj, 0));

    // quaternion not normalized; locks and a connected bone's location are said
    a = &s.armatures[ai];
    a->bones[bi].lock_rot[0] = true;
    a->bones[root].lock_scale[2] = true;
    mcp_t_has(&h, "travas e ligado", "set_pose",
              "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation\":[2,2,0,0],\"location\":[0,3,0]},\"baixo\":{\"scale\":2}}}",
              (const char* const[]){ "\"posed\":2", "\"cima rotation.x\"", "\"baixo scale.z\"", "connected", NULL });
    a = &s.armatures[ai];
    a->bones[bi].lock_rot[0] = a->bones[root].lock_scale[2] = false;
    CHECK(fabsf(a->bones[bi].quat[0] - sqrtf(0.5f)) < 1e-6f && a->bones[root].scale.x == 2.0f, "normalizado: %g",
          a->bones[bi].quat[0]);
    mcp_t_has(&h, "reset de um", "set_pose", "{\"armature\":\"Rig\",\"reset\":[\"baixo\"]}", (const char* const[]){ "\"posed\":1", NULL });
    a = &s.armatures[ai];
    CHECK(a->bones[root].scale.x == 1.0f && a->bones[bi].loc.y == 3.0f, "só o pedido volta");
    mcp_t_has(&h, "reset e depois a pose", "set_pose",
              "{\"armature\":\"Rig\",\"reset\":\"all\",\"bones\":{\"cima\":{\"rotation_euler\":[30,0,0]}}}",
              (const char* const[]){ "\"posed\":2", NULL });
    a = &s.armatures[ai];
    CHECK(a->bones[bi].loc.y == 0.0f && mcp_t_pose_error(&s, obj, 30) < 1e-5f, "reset antes da pose: %g", mcp_t_pose_error(&s, obj, 30));

    // keys at 1 (the current frame) and at 20 (another one: the view stays at frame 1)
    g_mcp_undos = 0;
    mcp_t_has(&h, "chave no 1", "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation\":[1,0,0,0]}},\"key\":true}",
              (const char* const[]){ "\"keyed\":4", "\"frame\":1", NULL });
    mcp_t_has(&h, "chave no 20, o quaternion do outro lado", "set_pose",
              "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation\":[-1,-1,0,0]}},\"key\":true,\"frame\":20}",
              (const char* const[]){ "\"keyed\":4", "\"frame\":20", NULL });
    CHECK(g_mcp_undos == 2 && s.frame_current == 1, "um passo por chamada (%d), quadro %d", g_mcp_undos, s.frame_current);
    CHECK(mcp_t_pose_error(&s, obj, 0) < 1e-5f, "no quadro 1 continua o repouso: %g", mcp_t_pose_error(&s, obj, 0));
    JsonDoc d;
    if (mcp_t_keys(&h, "get_keys", "{\"object\":\"Rig\",\"bone\":\"cima\",\"values_at\":[1,20]}", &d)) {
        const JsonValue* curves = json_get(&d.root, "curves");
        const JsonValue* keys = json_get(&d.root, "keys");
        bool good = json_len(curves) == 4 && json_len(keys) == 8; // rotation only: location and scale got no curve
        for (size_t k = 0; good && k < 8; k++) {
            const char* name = json_get_str(json_at(curves, (size_t)mcp_t_n(json_at(keys, k), 0)), "channel", "");
            double f = mcp_t_n(json_at(keys, k), 1), v = mcp_t_n(json_at(keys, k), 2);
            bool w = strcmp(name, "rotation.w") == 0, x = strcmp(name, "rotation.x") == 0;
            double want = f == 1 ? (w ? 1 : 0) : (w || x ? sqrt(0.5) : 0);
            good = (f == 1 || f == 20) && fabs(v - want) < 1e-5;
        }
        CHECK(good, "get_keys: 4 curvas, chaves em 1 e 20, no mesmo hemisfério");
        json_free(&d);
    }

    // render_view at a frame shows the movement and gives the scene back
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Vermelho\",\"base_color\":[0,0,0],\"emission_color\":[1,0,0],\"emission_strength\":1,\"assign_to\":[\"Tubo\"]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":0}}", &e2));
    CHECK(!e && !e2, "o tubo vermelho no escuro");
    double cx[2] = { 0, 0 }, cy[2] = { 0, 0 };
    for (int k = 0; k < 2; k++) {
        char args[160], text[2048];
        int w = 0, hh = 0;
        snprintf(args, sizeof args, "{\"eye\":[8,0,1],\"target\":[1,0,1],\"frame\":%d,\"max_size\":128,\"samples\":1}", k ? 20 : 1);
        uint8_t* img = mcp_t_view(&h, args, &w, &hh, text, sizeof text);
        double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx[k], &cy[k]) : 0;
        CHECK(cover > 0.005, "o tubo aparece no quadro %d: %.3f %s", k ? 20 : 1, cover, text);
        free(img);
    }
    // seen from +X the image's right is +Y: at 20 the upper half bends to -Y (left) and comes down
    CHECK(fabs(cx[0]) < 0.03 && cx[1] < cx[0] - 0.05 && cy[1] < cy[0] - 0.05, "o movimento: x %.3f -> %.3f, y %.3f -> %.3f", cx[0], cx[1],
          cy[0], cy[1]);
    CHECK(s.frame_current == 1 && mcp_t_pose_error(&s, obj, 0) < 1e-5f, "render_view devolve a cena");
    free(mcp_t_tool(&h, "set_frame", "{\"frame\":20}", &e));
    CHECK(!e && mcp_t_pose_error(&s, obj, 90) < 1e-4f, "no quadro 20 os vértices dobrados: %g", mcp_t_pose_error(&s, obj, 90));

    // keys of the same bone through set_keys, then a pose over an animated channel: it shows, and is said to be passing
    free(mcp_t_tool(&h, "set_keys",
                    "{\"object\":\"Rig\",\"bone\":\"cima\",\"channel\":\"rotation_euler\",\"interpolation\":\"LINEAR\",\"keys\":[[40,-45,0,0]]}",
                    &e));
    free(mcp_t_tool(&h, "set_frame", "{\"frame\":40}", &e2));
    CHECK(!e && !e2 && mcp_t_pose_error(&s, obj, -45) < 1e-4f, "a chave do set_keys: %g", mcp_t_pose_error(&s, obj, -45));
    int steps = g_mcp_undos;
    mcp_t_has(&h, "pose sobre canal animado", "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation_euler\":[60,0,0]}}}",
              (const char* const[]){ "\"keyed\":0", "key:true", NULL });
    CHECK(g_mcp_undos == steps + 1 && mcp_t_pose_error(&s, obj, 60) < 1e-5f, "a pose aparece até mudar de quadro: %g",
          mcp_t_pose_error(&s, obj, 60));
    // keying at the current frame keeps the pose, and an animated channel not given keeps what the AI posed before
    mcp_t_has(&h, "chave só da escala", "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"scale\":[1,1,1]}},\"key\":true}",
              (const char* const[]){ "\"keyed\":3", "\"frame\":40", NULL });
    CHECK(mcp_t_pose_error(&s, obj, 60) < 1e-5f, "a rotação não chaveada fica na vista: %g", mcp_t_pose_error(&s, obj, 60));

    // a locked curve refuses the whole call
    Action* act = scene_action(&s, s.objects[arm].layer_action[0]);
    for (int i = 0; act && i < act->curve_count; i++)
        if (act->curves[i].channel == CH_ROT_X) act->curves[i].lock = true;
    mcp_t_pose_refused(&h, arm,
                       "{\"armature\":\"Rig\",\"bones\":{\"baixo\":{\"scale\":2},\"cima\":{\"rotation\":[1,0,0,0]}},\"key\":true}",
                       "rotation.x");
    scene_clear(&s);
}

// --- set_weights / get_weights ----------------------------------------------------------------------------------------

#define MCP_T_W_NU 25u
#define MCP_T_W_RINGS 40u // 1000 vertices

// Weight, group and layer state of a mesh as one number.
static uint64_t mcp_t_weights_hash(const Mesh* m) {
    uint64_t h = 1469598103934665603ull ^ (uint64_t)m->vgroup_count ^ ((uint64_t)(m->vgroup_active + 1) << 16);
    for (int g = 0; g < m->vgroup_count; g++)
        for (uint32_t v = 0; v < m->vert_count; v++) {
            uint32_t bits;
            memcpy(&bits, &m->vgroups[g].w[v], sizeof bits);
            h = (h ^ bits) * 1099511628211ull;
        }
    return h ^ (m->skl ? m->skl->revision : 0);
}

static void mcp_t_weights_refused(McpHost* h, int mi, const char* args, const char* words) {
    const Mesh* m = &h->scene->meshes[mi];
    uint64_t before = mcp_t_weights_hash(m);
    int steps = g_mcp_undos;
    mcp_t_view_refused(h, "set_weights", args, words);
    CHECK(mcp_t_weights_hash(m) == before && g_mcp_undos == steps, "recusada não muda nada nem faz passo: %.200s", args);
}

// get_weights in pages of `page`: each pair once, equal to the mesh's weight (6 digits); the pairs read, -1 on an error.
static long mcp_t_weights_pages(McpHost* h, const Mesh* m, const char* object, const char* group, uint32_t page, float min) {
    int g = mesh_vgroup_find(m, group);
    uint8_t* seen = calloc(m->vert_count, 1);
    long start = 0, got = 0, total = -2;
    bool good = g >= 0 && seen;
    while (good && start >= 0) {
        char args[300];
        snprintf(args, sizeof args, "{\"object\":\"%s\",\"group\":\"%s\",\"start\":%ld,\"count\":%u,\"min\":%g}", object, group, start,
                 page, min);
        JsonDoc d;
        if (!mcp_t_keys(h, "get_weights", args, &d)) {
            good = false;
            break;
        }
        const JsonValue* pairs = json_get(&d.root, "pairs");
        total = (long)json_num(json_get(&d.root, "total"), -3);
        good = pairs && json_len(pairs) <= page;
        for (size_t i = 0; good && i < json_len(pairs); i++, got++) {
            double v = mcp_t_n(json_at(pairs, i), 0), w = mcp_t_n(json_at(pairs, i), 1);
            good = v >= 0 && v < m->vert_count && !seen[(uint32_t)v] && fabs(w - m->vgroups[g].w[(uint32_t)v]) < 1e-5;
            if (good) seen[(uint32_t)v] = 1;
        }
        start = (long)json_num(json_get(&d.root, "next"), -1);
        json_free(&d);
    }
    for (uint32_t v = 0; good && v < m->vert_count; v++)
        good = seen[v] == (m->vgroups[g].w[v] > 0.0f && m->vgroups[g].w[v] >= min);
    free(seen);
    return good && got == total ? got : -1;
}

// set_weights of every vertex of the test tube in `group`, by ring (below the joint, the joint, above it).
static char* mcp_t_ring_weights(const char* group, float below, float joint, float above) {
    size_t cap = 4096, len = 0;
    char* a = malloc(cap);
    if (!a) return NULL;
    len += (size_t)snprintf(a, cap, "{\"object\":\"Tubo\",\"group\":\"%s\",\"all\":true,\"weights\":[", group);
    for (uint32_t i = 0; i < MCP_T_POSE_NU * MCP_T_POSE_RINGS; i++) {
        uint32_t ring = i / MCP_T_POSE_NU;
        len += (size_t)snprintf(a + len, cap - len, "%s%g", i ? "," : "", ring < 4 ? below : ring > 4 ? above : joint);
    }
    snprintf(a + len, cap - len, "]}");
    return a;
}

static void test_mcp_weights(void) {
    printf("MCP: set_weights e get_weights (pesos exatos, normalizar, pose, travas, camadas, desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false, e2 = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_BIND_BONES, &e));
    bool made = mcp_t_cylinder(&h, "Tubo", MCP_T_POSE_NU, MCP_T_POSE_RINGS);
    free(mcp_t_tool(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\",\"weights\":\"empty\"}", &e2));
    int obj = mcp_t_find(&s, "Tubo"), arm = mcp_t_find(&s, "Rig");
    CHECK(!e && !e2 && made && obj >= 0 && arm >= 0, "o tubo preso ao armature");
    if (!made || obj < 0 || arm < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    Mesh* m = &s.meshes[mi];
    int low = mesh_vgroup_find(m, "baixo"), up = mesh_vgroup_find(m, "cima");
    CHECK(low >= 0 && up >= 0, "os grupos");
    if (low < 0 || up < 0) {
        scene_clear(&s);
        return;
    }

    // posed first, with no key: the weights then move the vertices, and the pose stays
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation_euler\":[90,0,0]}}}", &e));
    McpTState before = mcp_t_state(&s);
    uint32_t rebuilds = g_mesh_rebuild_count, topo = m->topo_stamp;
    g_mcp_undos = 0;
    char* a = mcp_t_ring_weights("baixo", 1.0f, 0.5f, 0.0f);
    if (!a) {
        scene_clear(&s);
        return;
    }
    mcp_t_has(&h, "os pesos de baixo", "set_weights", a,
              (const char* const[]){ "\"group\":\"baixo\"", "\"changed\":40", "\"in_group\":40", NULL });
    free(a);
    a = mcp_t_ring_weights("cima", 0.0f, 0.5f, 1.0f);
    mcp_t_has(&h, "os pesos de cima", "set_weights", a, (const char* const[]){ "\"changed\":40", "\"in_group\":40", NULL });
    free(a);
    m = &s.meshes[mi];
    bool exact = true;
    for (uint32_t i = 0; i < m->vert_count; i++) {
        uint32_t ring = i / MCP_T_POSE_NU;
        exact = exact && mesh_weight(m, low, i) == (ring < 4 ? 1.0f : ring > 4 ? 0.0f : 0.5f) &&
                mesh_weight(m, up, i) == (ring < 4 ? 0.0f : ring > 4 ? 1.0f : 0.5f);
    }
    CHECK(exact && g_mcp_undos == 2, "pesos exatos, um passo por chamada (%d)", g_mcp_undos);
    CHECK(g_mesh_rebuild_count == rebuilds && m->topo_stamp == topo, "nenhuma reconstrução");
    CHECK(mcp_t_pose_error(&s, obj, 90) < 1e-5f, "os vértices na pose: erro %g", mcp_t_pose_error(&s, obj, 90));
    McpTState after = mcp_t_state(&s);
    uint64_t hash = mcp_t_weights_hash(m);
    mcp_t_state_restore(&s, &before);
    m = &s.meshes[mi];
    float sum = 0.0f;
    for (int g = 0; g < m->vgroup_count; g++)
        for (uint32_t i = 0; i < m->vert_count; i++) sum += mesh_weight(m, g, i);
    CHECK(sum == 0.0f, "desfazer volta os grupos vazios (soma %g)", sum);
    mcp_t_state_restore(&s, &after);
    m = &s.meshes[mi];
    CHECK(mcp_t_weights_hash(m) == hash, "refazer");
    mcp_t_state_free(&before);
    mcp_t_state_free(&after);

    // the same values again: nothing changes, no step
    g_mcp_undos = 0;
    mcp_t_has(&h, "o mesmo peso", "set_weights", "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,1,32],\"weights\":[1,1,0.5]}",
              (const char* const[]){ "\"changed\":0", NULL });
    CHECK(g_mcp_undos == 0, "sem mudança, sem passo (%d)", g_mcp_undos);

    // refusals: each says how to fix it
    char text[200];
    snprintf(text, sizeof text, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"value\":0.2,\"topo\":%u}", topo + 1);
    mcp_t_weights_refused(&h, mi, text, "call get_mesh again");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,72],\"value\":0.2}", "from 0 to 71");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[-1],\"value\":0.2}", "from 0 to 71");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[3,3],\"value\":0.2}", "repeats");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,1],\"weights\":[1]}", "2 vertices");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"all\":true,\"weights\":[1,1]}", "72 vertices");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"weights\":[\"a\"]}", "weights[0]");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"weights\":[1],\"value\":1}", "not both");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0]}", "\"value\"");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"value\":\"1\"}", "\"value\"");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"all\":true,\"value\":1}", "not both");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"value\":1}", "\"all\":true");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[],\"value\":1}", "\"all\":true");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"verts\":[0],\"value\":1}", "\"group\"");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"meio\",\"verts\":[0],\"value\":1}", "\"create\":true");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"meio\",\"verts\":[0],\"value\":1}", "baixo");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"meio\",\"create\":true,\"verts\":[0],\"mode\":\"remove\"}",
                          "nothing to remove");
    mcp_t_weights_refused(&h, mi,
                          "{\"object\":\"Tubo\",\"group\":\"0123456789012345678901234567890123456789012345678901234567890123\","
                          "\"create\":true,\"verts\":[0],\"value\":1}",
                          "63");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"value\":1,\"mode\":\"mix\"}", "replace");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"value\":1,\"mode\":\"remove\"}",
                          "takes no");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"value\":1,\"normalize\":1}", "true or false");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Rig\",\"group\":\"baixo\",\"verts\":[0],\"value\":1}", "MESH");
    h.access = MCP_ACCESS_READ;
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0],\"value\":0.2}", "read only");
    h.access = MCP_ACCESS_EDIT;

    // replace, add and subtract clamp to 0..1; remove takes out
    g_mcp_undos = 0;
    snprintf(text, sizeof text, "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,1],\"weights\":[7,-3],\"topo\":%u}", topo);
    mcp_t_has(&h, "fora de 0..1", "set_weights", text, (const char* const[]){ "\"changed\":1", "\"in_group\":39", NULL });
    CHECK(mesh_weight(m, low, 0) == 1.0f && mesh_weight(m, low, 1) == 0.0f, "cortado em 0..1");
    mcp_t_has(&h, "somar", "set_weights", "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,1],\"value\":0.25,\"mode\":\"add\"}",
              (const char* const[]){ "\"changed\":1", NULL });
    CHECK(mesh_weight(m, low, 0) == 1.0f && mesh_weight(m, low, 1) == 0.25f, "somado: %g %g", mesh_weight(m, low, 0), mesh_weight(m, low, 1));
    mcp_t_has(&h, "subtrair", "set_weights", "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,1],\"value\":0.5,\"mode\":\"subtract\"}",
              (const char* const[]){ "\"changed\":2", NULL });
    CHECK(mesh_weight(m, low, 0) == 0.5f && mesh_weight(m, low, 1) == 0.0f, "subtraído");
    mcp_t_has(&h, "remover", "set_weights", "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[0,2],\"mode\":\"remove\"}",
              (const char* const[]){ "\"changed\":2", NULL });
    CHECK(mesh_weight(m, low, 0) == 0.0f && mesh_weight(m, low, 2) == 0.0f && mesh_weight(m, low, 3) == 1.0f && g_mcp_undos == 4,
          "removidos só os pedidos, %d passos", g_mcp_undos);

    // normalize: only the vertices sent; each one sums 1 after
    mesh_set_weight(m, low, 8, 0.3f), mesh_set_weight(m, up, 8, 0.0f);
    mesh_set_weight(m, low, 9, 1.0f), mesh_set_weight(m, up, 9, 0.0f);
    mesh_set_weight(m, low, 10, 0.2f), mesh_set_weight(m, up, 10, 0.2f);
    mesh_weights_changed(m);
    mcp_t_has(&h, "normalizar", "set_weights", "{\"object\":\"Tubo\",\"group\":\"cima\",\"verts\":[9],\"value\":1,\"normalize\":true}",
              (const char* const[]){ "\"changed\":1", NULL });
    CHECK(mesh_weight(m, low, 9) == 0.5f && mesh_weight(m, up, 9) == 0.5f, "0,5 e 0,5: %g %g", mesh_weight(m, low, 9),
          mesh_weight(m, up, 9));
    CHECK(mesh_weight(m, low, 8) == 0.3f && mesh_weight(m, low, 10) == 0.2f && mesh_weight(m, up, 10) == 0.2f, "os outros vértices ficam");
    mcp_t_has(&h, "normalizar um só grupo", "set_weights",
              "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[8],\"value\":0.3,\"normalize\":true}",
              (const char* const[]){ "\"changed\":1", NULL });
    CHECK(mesh_weight(m, low, 8) == 1.0f, "sozinho vira 1: %g", mesh_weight(m, low, 8));
    g_mcp_undos = 0;
    mcp_t_has(&h, "normalizar que volta ao mesmo", "set_weights",
              "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[8],\"value\":0.4,\"normalize\":true}",
              (const char* const[]){ "\"changed\":0", NULL });
    CHECK(mesh_weight(m, low, 8) == 1.0f && g_mcp_undos == 0, "nada mudou, nenhum passo (%d)", g_mcp_undos);

    // a locked group is left alone: refused as the target, kept by normalize
    skin_group_set_locked(m, up, true);
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Tubo\",\"group\":\"cima\",\"verts\":[9],\"value\":1}", "locked");
    mcp_t_has(&h, "sem normalizar, com travado", "set_weights",
              "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[9],\"value\":0.125}", (const char* const[]){ "\"changed\":1", NULL });
    CHECK(mesh_weight(m, up, 9) == 0.5f && mesh_weight(m, low, 9) == 0.125f, "travado fica: %g %g", mesh_weight(m, low, 9),
          mesh_weight(m, up, 9));
    mcp_t_has(&h, "o livre completa o travado", "set_weights",
              "{\"object\":\"Tubo\",\"group\":\"baixo\",\"verts\":[9],\"value\":0.125,\"normalize\":true}",
              (const char* const[]){ "\"changed\":1", NULL });
    CHECK(mesh_weight(m, up, 9) == 0.5f && mesh_weight(m, low, 9) == 0.5f, "0,5 travado + 0,5: %g %g", mesh_weight(m, low, 9),
          mesh_weight(m, up, 9));
    mcp_t_has(&h, "travado na leitura", "get_weights", "{\"object\":\"Tubo\"}",
              (const char* const[]){ "\"name\":\"cima\"", "\"locked\":true", NULL });
    skin_group_set_locked(m, up, false);

    // a new group: made only with create, the person's active group stays, undo takes it away
    int active = m->vgroup_active = low;
    before = mcp_t_state(&s);
    g_mcp_undos = 0;
    mcp_t_has(&h, "grupo novo", "set_weights", "{\"object\":\"Tubo\",\"group\":\"meio\",\"create\":true,\"verts\":[32,33],\"value\":0.75}",
              (const char* const[]){ "\"group\":\"meio\"", "\"created\":true", "\"changed\":2", "\"in_group\":2", NULL });
    m = &s.meshes[mi];
    int mid = mesh_vgroup_find(m, "meio");
    CHECK(mid == 2 && mesh_weight(m, mid, 32) == 0.75f && m->vgroup_active == active && g_mcp_undos == 1, "o grupo, o ativo e 1 passo");
    mcp_t_state_restore(&s, &before);
    mcp_t_state_free(&before);
    m = &s.meshes[mi];
    CHECK(m->vgroup_count == 2 && mesh_vgroup_find(m, "meio") < 0, "desfazer tira o grupo novo (%d)", m->vgroup_count);

    // skin layers: the active layer is written, the groups hold the result of the layers; undo brings both back
    CHECK(skin_layers_enable(m) && skin_layer_add(m, "Ajuste") == 1, "duas camadas");
    skin_layers_compose(m);
    float base_low = skin_layer_weight(m, 0, low, 0), base_up = skin_layer_weight(m, 0, up, 32), out_up = mesh_weight(m, up, 32);
    before = mcp_t_state(&s);
    g_mcp_undos = 0;
    mcp_t_has(&h, "na camada ativa", "set_weights", "{\"object\":\"Tubo\",\"group\":\"cima\",\"verts\":[32],\"value\":0.25}",
              (const char* const[]){ "\"changed\":1", "\"skin_layer\":\"Ajuste\"", NULL });
    m = &s.meshes[mi];
    CHECK(skin_layer_weight(m, 1, up, 32) == 0.25f && skin_layer_weight(m, 0, up, 32) == base_up &&
              skin_layer_weight(m, 0, low, 0) == base_low && m->skl && !m->skl->editing && g_mcp_undos == 1,
          "só a camada ativa: %g %g", skin_layer_weight(m, 1, up, 32), skin_layer_weight(m, 0, up, 32));
    float composed = mesh_weight(m, up, 32);
    skin_layers_compose(m);
    CHECK(mesh_weight(m, up, 32) == composed && composed != out_up, "os grupos são o resultado das camadas: %g -> %g", out_up, composed);
    mcp_t_state_restore(&s, &before);
    mcp_t_state_free(&before);
    m = &s.meshes[mi];
    CHECK(skin_layer_weight(m, 1, up, 32) == 0.0f && mesh_weight(m, up, 32) == out_up, "desfazer volta a camada e o resultado: %g",
          mesh_weight(m, up, 32));
    skin_layer_set_enabled(m, 1, false);
    mcp_t_has(&h, "camada desligada avisa", "set_weights", "{\"object\":\"Tubo\",\"group\":\"cima\",\"verts\":[32],\"value\":0.25}",
              (const char* const[]){ "\"warnings\"", "does not show", NULL });
    scene_clear(&s);
}

static void test_mcp_weights_pages(void) {
    printf("MCP: 1000 pesos num passo, paginação do get_weights e 1 milhão de pares\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool made = mcp_t_cylinder(&h, "Mil", MCP_T_W_NU, MCP_T_W_RINGS);
    int obj = mcp_t_find(&s, "Mil");
    CHECK(made && obj >= 0, "o tubo de 1000 vértices");
    if (!made || obj < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    size_t cap = 40000, len = 0;
    char* a = malloc(cap);
    if (!a) {
        scene_clear(&s);
        return;
    }
    len += (size_t)snprintf(a, cap, "{\"object\":\"Mil\",\"group\":\"g\",\"create\":true,\"verts\":[");
    for (int i = 999; i >= 0; i--) len += (size_t)snprintf(a + len, cap - len, "%d%s", i, i ? "," : "");
    len += (size_t)snprintf(a + len, cap - len, "],\"weights\":[");
    for (int i = 999; i >= 0; i--) len += (size_t)snprintf(a + len, cap - len, "%.6g%s", (float)(i % 101) / 100.0f, i ? "," : "]}");
    uint32_t rebuilds = g_mesh_rebuild_count;
    g_mcp_undos = 0;
    mcp_t_has(&h, "1000 pesos", "set_weights", a, (const char* const[]){ "\"changed\":990", "\"in_group\":990", NULL });
    free(a);
    const Mesh* m = &s.meshes[mi];
    int g = mesh_vgroup_find(m, "g");
    bool exact = g >= 0;
    for (uint32_t i = 0; exact && i < 1000; i++) exact = fabsf(mesh_weight(m, g, i) - (float)(i % 101) / 100.0f) < 1e-6f;
    CHECK(exact && g_mcp_undos == 1 && g_mesh_rebuild_count == rebuilds, "exatos, 1 passo (%d), sem reconstrução", g_mcp_undos);

    h.access = MCP_ACCESS_READ;
    CHECK(mcp_t_weights_pages(&h, m, "Mil", "g", 7, 0.0f) == 990, "páginas de 7 juntam os 990 pares");
    CHECK(mcp_t_weights_pages(&h, m, "Mil", "g", 50000, 0.0f) == 990, "uma página só");
    long high = mcp_t_weights_pages(&h, m, "Mil", "g", 100, 0.5f);
    CHECK(high > 400 && high < 520, "min filtra: %ld", high);
    mcp_t_has(&h, "os grupos", "get_weights", "{\"object\":\"Mil\"}",
              (const char* const[]){ "\"verts\":1000", "\"topo\":", "\"name\":\"g\"", "\"in_group\":990", "\"locked\":false", NULL });
    mcp_t_has(&h, "depois do fim", "get_weights", "{\"object\":\"Mil\",\"group\":\"g\",\"start\":5000}",
              (const char* const[]){ "\"pairs\":[]", "\"next\":null", NULL });
    mcp_t_view_refused(&h, "get_weights", "{\"object\":\"Mil\",\"group\":\"h\"}", "\"g\"");
    mcp_t_view_refused(&h, "get_weights", "{\"object\":\"Mil\",\"group\":\"g\",\"count\":50001}", "\"count\"");
    mcp_t_view_refused(&h, "get_weights", "{\"object\":\"Mil\",\"group\":\"g\",\"start\":-1}", "\"start\"");
    mcp_t_view_refused(&h, "get_weights", "{\"object\":\"Mil\",\"group\":\"g\",\"min\":2}", "\"min\"");
    mcp_t_view_refused(&h, "get_weights", "{\"object\":\"Mil\",\"count\":5}", "\"group\"");
    mcp_t_view_refused(&h, "get_weights", "{\"object\":\"Mil\",\"group\":\"g\",\"topo\":1}", "call get_mesh again");
    h.access = MCP_ACCESS_EDIT;
    CHECK(g_mcp_undos == 1, "ler não é passo: %d", g_mcp_undos);
    scene_clear(&s);

    // 1 million pairs through the protocol
    scene_init_empty(&s);
    obj = mcp_t_cube_object(&h);
    CHECK(obj >= 0, "o cubo");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    mi = s.objects[obj].mesh;
    Mesh* big = &s.meshes[mi];
    while (big->vert_count < 1000000u) {
        uint32_t i = big->vert_count;
        mesh_add_vert(big, v3((float)(i % 1000) * 0.01f, (float)(i / 1000) * 0.01f, 0));
    }
    mesh_rebuild(big);
    cap = 6000000;
    a = malloc(cap);
    if (!a) {
        scene_clear(&s);
        return;
    }
    len = (size_t)snprintf(a, cap, "{\"object\":\"%s\",\"group\":\"g\",\"create\":true,\"all\":true,\"weights\":[", s.objects[obj].name);
    for (uint32_t i = 0; i < big->vert_count; i++) len += (size_t)snprintf(a + len, cap - len, "%s%s", i ? "," : "", i & 1 ? "0.25" : "0.5");
    snprintf(a + len, cap - len, "]}");
    bool e = false;
    double took = 1e9; // the best of up to 5 runs (a busy machine): the group goes away between them
    char* t = NULL;
    for (int run = 0; run < 5 && !(took < 1.0) && !e; run++) {
        free(t);
        g_mcp_undos = 0;
        g = mesh_vgroup_find(&s.meshes[mi], "g");
        if (g >= 0) mesh_vgroup_remove(&s.meshes[mi], g);
        double t0 = tl_time_seconds();
        t = mcp_t_tool_big(&h, "set_weights", a, &e);
        double one = tl_time_seconds() - t0;
        if (one < took) took = one;
    }
    printf("  1 milhão de pares: %.3f s\n", took);
    CHECK(!e && t && strstr(t, "\"changed\":1000000") && took < 1.0 && g_mcp_undos == 1, "1 milhão de pares: %.3f s %.300s", took,
          t ? t : "");
    free(t);
    free(a);
    scene_clear(&s);
}

// --- S5: symmetrize, roll_to, bone collections, mirrored weights, the active group ------------------------------------

static vec3 mcp_t_bone_z(const Bone* b) {
    mat4 r = bone_rest_matrix(b->head, b->tail, b->roll);
    return v3(r.m[8], r.m[9], r.m[10]);
}

static float mcp_t_dist(vec3 a, vec3 b) { return v3_len(v3_sub(a, b)); }

static void test_mcp_rig_helpers(void) {
    printf("MCP: S5 symmetrize, roll_to, coleções de ossos (valores exatos, recusas, desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    g_mcp_undos = 0;
    mcp_t_has(&h, "lado .L com roll_to e coleção", "create_bones",
              "{\"armature\":\"Boneco\",\"create\":true,\"bones\":["
              "{\"name\":\"coluna\",\"head\":[0,0,1],\"tail\":[0,0,1.5],\"collection\":\"Corpo\"},"
              "{\"name\":\"ombro.L\",\"head\":[0.1,0,1.5],\"tail\":[0.4,0,1.5],\"parent\":\"coluna\",\"roll\":20},"
              "{\"name\":\"braco.L\",\"head\":[0.4,0,1.5],\"tail\":[0.8,0,1.2],\"parent\":\"ombro.L\",\"connected\":true,"
              "\"roll_to\":[0,-1,0],\"collection\":[\"FK\",\"Corpo\"]}]}",
              (const char* const[]){ "\"total\":3", NULL });
    int obj = mcp_t_find(&s, "Boneco");
    CHECK(obj >= 0, "o armature");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    int ai = s.objects[obj].armature;
    Armature* a = &s.armatures[ai];
    const Bone* l = mcp_t_bone(a, "braco.L");
    CHECK(l && mcp_t_dist(mcp_t_bone_z(l), v3(0, -1, 0)) < 1e-5f, "roll_to: o eixo Z do osso aponta para -Y");
    CHECK(a->collection_count == 2 && strcmp(a->collections[0].name, "Corpo") == 0 && strcmp(a->collections[1].name, "FK") == 0 &&
              l && l->collections == 3u && mcp_t_bone(a, "coluna")->collections == 1u && mcp_t_bone(a, "ombro.L")->collections == 0u,
          "as coleções criadas e os ossos nelas (%d)", a->collection_count);

    // symmetrize: +x is the source; the person's selection stays; one step, undo takes it back
    Armature before;
    CHECK(armature_copy(&before, a), "cópia do desfazer");
    for (int i = 0; i < a->bone_count; i++) a->bones[i].select = i == armature_find_bone(a, "coluna");
    g_mcp_undos = 0;
    mcp_t_has(&h, "simetrizar", "create_bones", "{\"armature\":\"Boneco\",\"symmetrize\":\"+x\"}",
              (const char* const[]){ "\"total\":5", "\"mirrored\":[", "\"braco.R\"", "\"ombro.R\"", NULL });
    a = &s.armatures[ai];
    CHECK(a->bone_count == 5 && g_mcp_undos == 1, "5 ossos, 1 passo (%d)", g_mcp_undos);
    const Bone *sl = mcp_t_bone(a, "ombro.L"), *sr = mcp_t_bone(a, "ombro.R"), *br = mcp_t_bone(a, "braco.R");
    l = mcp_t_bone(a, "braco.L");
    CHECK(sr && br && l && mcp_t_dist(sr->head, v3(-0.1f, 0, 1.5f)) < 1e-6f && mcp_t_dist(sr->tail, v3(-0.4f, 0, 1.5f)) < 1e-6f &&
              mcp_t_dist(br->head, v3(-0.4f, 0, 1.5f)) < 1e-6f && mcp_t_dist(br->tail, v3(-0.8f, 0, 1.2f)) < 1e-6f,
          "as juntas espelhadas");
    if (sr && br && l && sl) {
        CHECK(fabsf(sr->roll + sl->roll) < 1e-5f && fabsf(sl->roll - 20.0f * TL_PI / 180.0f) < 1e-5f, "roll espelhado: %g %g", sl->roll, sr->roll);
        CHECK(mcp_t_dist(mcp_t_bone_z(br), v3(0, -1, 0)) < 1e-5f, "o Z do braco.R também para -Y");
        CHECK(br->parent == armature_find_bone(a, "ombro.R") && br->connected &&
                  sr->parent == armature_find_bone(a, "coluna") && br->collections == 3u,
              "pai espelhado, ligado e nas mesmas coleções");
    }
    CHECK(mcp_t_bone(a, "coluna")->select && !mcp_t_bone(a, "braco.L")->select && br && !br->select, "a seleção da pessoa fica");
    armature_free(a);
    CHECK(armature_copy(a, &before), "desfeito");
    armature_free(&before);
    CHECK(a->bone_count == 3, "desfazer volta os 3 ossos");
    mcp_t_has(&h, "de novo, com um osso na mesma chamada", "create_bones",
              "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"mao.L\",\"head\":[0.8,0,1.2],\"tail\":[0.9,0,1.1],"
              "\"parent\":\"braco.L\"}],\"symmetrize\":\"+x\"}",
              (const char* const[]){ "\"total\":7", "\"mao.R\"", NULL });
    a = &s.armatures[ai];

    // source -x: the .R side is copied over the .L side
    free(mcp_t_tool(&h, "create_bones", "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"mao.R\",\"tail\":[-1,0,1]}]}", NULL));
    mcp_t_has(&h, "fonte -x", "create_bones", "{\"armature\":\"Boneco\",\"symmetrize\":\"-x\"}",
              (const char* const[]){ "\"total\":7", NULL });
    a = &s.armatures[ai];
    CHECK(mcp_t_dist(mcp_t_bone(a, "mao.L")->tail, v3(1, 0, 1)) < 1e-6f, "mao.L recebeu a de mao.R");

    // collections: hide, remove, make
    mcp_t_has(&h, "esconder a coleção", "create_bones", "{\"armature\":\"Boneco\",\"collections\":{\"FK\":{\"visible\":false},\"IK\":{}}}",
              (const char* const[]){ "\"total\":7", NULL });
    a = &s.armatures[ai];
    CHECK(a->collection_count == 3 && !a->collections[1].visible && armature_bone_visible(a, armature_find_bone(a, "coluna")),
          "FK escondida, IK criada");
    free(mcp_t_tool(&h, "create_bones", "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"braco.L\",\"collection\":\"FK\"}]}", NULL));
    a = &s.armatures[ai];
    CHECK(!armature_bone_visible(a, armature_find_bone(a, "braco.L")), "o osso só na coleção escondida some");
    h.access = MCP_ACCESS_READ;
    mcp_t_has(&h, "get_bones com coleções", "get_bones", "{\"armature\":\"Boneco\"}",
              (const char* const[]){ "\"collections\":[{\"name\":\"Corpo\",\"visible\":true},{\"name\":\"FK\",\"visible\":false}",
                                     "\"collections\":[\"FK\"]", "\"visible\":false", NULL });
    h.access = MCP_ACCESS_EDIT;
    mcp_t_has(&h, "remover a coleção", "create_bones", "{\"armature\":\"Boneco\",\"collections\":{\"FK\":{\"remove\":true}}}",
              (const char* const[]){ "\"total\":7", NULL });
    a = &s.armatures[ai];
    CHECK(a->collection_count == 2 && armature_bone_visible(a, armature_find_bone(a, "braco.L")), "coleção removida");

    // refusals: nothing changes
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"coluna\",\"roll\":1,\"roll_to\":[0,1,0]}]}", "not both");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"coluna\",\"roll_to\":[0,0,0]}]}", "roll_to");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"coluna\",\"roll_to\":[0,0,5]}]}", "along the bone");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"bones\":[{\"name\":\"coluna\",\"collection\":3}]}", "collection");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"symmetrize\":\"x\"}", "+x");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"collections\":{\"Nada\":{\"remove\":true}}}", "Nada");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"collections\":{\"Corpo\":{\"visible\":1}}}", "true or false");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Boneco\",\"collections\":{\"Corpo\":{\"hidden\":true}}}", "visible");
    mcp_t_bones_refused(&h, ai, "{\"armature\":\"Solto\",\"create\":true,\"bones\":[{\"name\":\"a\",\"head\":[0,0,0],\"tail\":[0,0,1]}],"
                                "\"symmetrize\":\"+x\"}",
                        ".L");
    CHECK(mcp_t_find(&s, "Solto") < 0, "o armature recusado não é criado");
    scene_clear(&s);
}

static void test_mcp_weights_mirror(void) {
    printf("MCP: S5 espelhar pesos e escolher o grupo ativo (valores exatos, desfazer)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    // two mirrored quads (4..7 mirror 0..3) and a triangle with no mirror
    free(mcp_t_tool(&h, "create_mesh",
                    "{\"name\":\"Par\",\"verts\":[0.2,0,0, 0.6,0,0, 0.6,0,1, 0.2,0,1, -0.2,0,0, -0.6,0,0, -0.6,0,1, -0.2,0,1,"
                    " 2,0,0, 3,0,0, 3,0,1],\"faces\":[[0,1,2,3],[4,7,6,5],[8,9,10]]}",
                    &e));
    int obj = mcp_t_find(&s, "Par");
    CHECK(!e && obj >= 0, "a malha");
    if (obj < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    free(mcp_t_tool(&h, "set_weights",
                    "{\"object\":\"Par\",\"group\":\"braco.L\",\"create\":true,\"verts\":[0,1,2,3],\"weights\":[1,0.75,0.5,0.25]}", &e));
    Mesh* m = &s.meshes[mi];
    int L = mesh_vgroup_find(m, "braco.L");
    CHECK(!e && L >= 0, "o grupo .L");
    McpTState before = mcp_t_state(&s);
    int active = m->vgroup_active;
    uint64_t hash = mcp_t_weights_hash(m);
    g_mcp_undos = 0;
    mcp_t_has(&h, "espelhar o grupo", "set_weights", "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror\":{}}",
              (const char* const[]){ "\"group\":\"braco.L\"", "\"mirrored_to\":\"braco.R\"", "\"created\":true", "\"changed\":4",
                                     "\"unmatched_verts\":3", NULL });
    m = &s.meshes[mi];
    L = mesh_vgroup_find(m, "braco.L");
    int R = mesh_vgroup_find(m, "braco.R");
    bool exact = L >= 0 && R >= 0;
    static const float want[4] = { 1.0f, 0.75f, 0.5f, 0.25f };
    for (uint32_t v = 0; exact && v < 11; v++)
        exact = mesh_weight(m, L, v) == (v < 4 ? want[v] : 0.0f) && mesh_weight(m, R, v) == (v >= 4 && v < 8 ? want[v - 4] : 0.0f);
    CHECK(exact, "pesos exatos: o .L fica, o .R é o espelho");
    CHECK(g_mcp_undos == 1 && m->vgroup_active == active, "1 passo (%d), o grupo ativo fica", g_mcp_undos);
    mcp_t_state_restore(&s, &before);
    m = &s.meshes[mi];
    CHECK(m->vgroup_count == 1 && mcp_t_weights_hash(m) == hash, "desfazer restaura tudo");
    mcp_t_state_free(&before);

    // the active group, without writing any weight
    free(mcp_t_tool(&h, "set_weights", "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror\":true}", &e));
    m = &s.meshes[mi];
    R = mesh_vgroup_find(m, "braco.R");
    hash = mcp_t_weights_hash(m);
    before = mcp_t_state(&s);
    active = m->vgroup_active;
    g_mcp_undos = 0;
    mcp_t_has(&h, "escolher o ativo", "set_weights", "{\"object\":\"Par\",\"group\":\"braco.R\",\"active\":true}",
              (const char* const[]){ "\"active_group\":\"braco.R\"", NULL });
    m = &s.meshes[mi];
    bool picked = m->vgroup_active == R && R != active;
    m->vgroup_active = active; // the hash counts the active group: compare the weights with the old one in place
    CHECK(picked && mcp_t_weights_hash(m) == hash && g_mcp_undos == 1, "só o ativo muda, 1 passo");
    m->vgroup_active = R;
    mcp_t_has(&h, "o ativo na lista", "get_weights", "{\"object\":\"Par\"}",
              (const char* const[]){ "\"active_group\":\"braco.R\"", NULL });
    mcp_t_state_restore(&s, &before);
    mcp_t_state_free(&before);
    m = &s.meshes[mi];
    CHECK(m->vgroup_active == active, "desfazer volta o ativo");

    // mirror_all: every .L/.R pair, from the side the weights are on
    free(mcp_t_tool(&h, "set_weights", "{\"object\":\"Par\",\"group\":\"coxa.R\",\"create\":true,\"verts\":[4,5],\"weights\":[0.5,0.125]}", &e));
    free(mcp_t_tool(&h, "set_weights", "{\"object\":\"Par\",\"group\":\"braco.L\",\"verts\":[0],\"value\":0.375}", &e));
    free(mcp_t_tool(&h, "set_weights", "{\"object\":\"Par\",\"group\":\"meio\",\"create\":true,\"verts\":[0],\"value\":1}", &e));
    before = mcp_t_state(&s);
    g_mcp_undos = 0;
    mcp_t_has(&h, "espelhar todos de +x", "set_weights", "{\"object\":\"Par\",\"mirror_all\":\"+x\"}",
              (const char* const[]){ "\"mirrored\":[{\"from\":\"braco.L\",\"to\":\"braco.R\"", "\"skipped\":[", "coxa", NULL });
    m = &s.meshes[mi];
    L = mesh_vgroup_find(m, "braco.L");
    R = mesh_vgroup_find(m, "braco.R");
    int T = mesh_vgroup_find(m, "coxa.R"), mid = mesh_vgroup_find(m, "meio");
    CHECK(mesh_weight(m, R, 4) == 0.375f && mesh_weight(m, L, 0) == 0.375f && mesh_weight(m, R, 7) == 0.25f &&
              mesh_weight(m, T, 4) == 0.5f && mesh_weight(m, mid, 0) == 1.0f && mesh_weight(m, mid, 4) == 0.0f &&
              mesh_vgroup_find(m, "coxa.L") < 0 && g_mcp_undos == 1,
          "o par de +x espelhado; o que só tem peso em -x e o sem lado ficam (%d passos)", g_mcp_undos);
    mcp_t_state_restore(&s, &before);
    mcp_t_state_free(&before);
    mcp_t_has(&h, "espelhar todos de -x", "set_weights", "{\"object\":\"Par\",\"mirror_all\":\"-x\"}",
              (const char* const[]){ "\"from\":\"coxa.R\",\"to\":\"coxa.L\"", NULL });
    m = &s.meshes[mi];
    T = mesh_vgroup_find(m, "coxa.L");
    CHECK(T >= 0 && mesh_weight(m, T, 0) == 0.5f && mesh_weight(m, T, 1) == 0.125f &&
              mesh_weight(m, mesh_vgroup_find(m, "coxa.R"), 4) == 0.5f,
          "coxa.L é o espelho de coxa.R");

    m = &s.meshes[mi];
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"meio\",\"mirror\":{}}", "flip_names");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"nada.L\",\"mirror\":{}}", "no vertex group");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror\":{},\"value\":1}", "alone");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror\":{\"tolerance\":-1}}", "tolerance");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror\":{\"flip\":true}}", "flip_names");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"mirror_all\":true}", "+x");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror_all\":\"+x\"}", "alone");
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"nada\",\"active\":true}", "no vertex group");
    skin_group_set_locked(m, mesh_vgroup_find(m, "braco.R"), true);
    mcp_t_weights_refused(&h, mi, "{\"object\":\"Par\",\"group\":\"braco.L\",\"mirror\":{}}", "locked");
    scene_clear(&s);
}

// --- S6: constraints and IK -------------------------------------------------------------------------------------------

static vec3 mcp_t_posed_tail(const Scene* s, int arm, const char* bone) {
    const Bone* b = mcp_t_bone(&s->armatures[s->objects[arm].armature], bone);
    return b ? bone_pose_tail(b) : v3(1e9f, 0, 0);
}

static vec3 mcp_t_posed_head(const Scene* s, int arm, const char* bone) {
    const Bone* b = mcp_t_bone(&s->armatures[s->objects[arm].armature], bone);
    return b ? bone_pose_head(b) : v3(1e9f, 0, 0);
}

// Which way the knee bends: from the hip-to-ankle line to the knee, unit length.
static vec3 mcp_t_bend(vec3 hip, vec3 knee, vec3 ankle) {
    vec3 line = v3_norm(v3_sub(ankle, hip)), k = v3_sub(knee, hip);
    return v3_norm(v3_sub(k, v3_scale(line, v3_dot(k, line))));
}

// The angle (degrees) from the knee's bend to the pole's side of the same line.
static float mcp_t_knee_to_pole(const Scene* s, int arm) {
    vec3 hip = mcp_t_posed_head(s, arm, "coxa"), knee = mcp_t_posed_head(s, arm, "canela"), foot = mcp_t_posed_tail(s, arm, "canela");
    vec3 line = v3_norm(v3_sub(foot, hip));
    vec3 k = mcp_t_bend(hip, knee, foot), p = mcp_t_bend(hip, mcp_t_posed_head(s, arm, "polo"), foot);
    return atan2f(v3_dot(v3_cross(p, k), line), v3_dot(p, k)) * 180.0f / TL_PI;
}

// The call is refused with `words`; the constraints of every bone, the object constraints and the undo stay.
static void mcp_t_cons_refused(McpHost* h, int arm, const char* args, const char* words) {
    Scene* s = h->scene;
    const Armature* a = &s->armatures[s->objects[arm].armature];
    int total = 0, ocons = s->rig.ocon_count, steps = g_mcp_undos;
    for (int i = 0; i < a->bone_count; i++) total += a->bones[i].con_count;
    BoneConstraint first[16];
    int kept = 0;
    for (int i = 0; i < a->bone_count; i++)
        for (int k = 0; k < a->bones[i].con_count && kept < 16; k++) first[kept++] = a->bones[i].cons[k];
    mcp_t_view_refused(h, "constraints", args, words);
    a = &s->armatures[s->objects[arm].armature];
    int now = 0, at = 0;
    bool same = true;
    for (int i = 0; i < a->bone_count; i++) {
        now += a->bones[i].con_count;
        for (int k = 0; k < a->bones[i].con_count && at < kept; k++)
            same = same && memcmp(&first[at++], &a->bones[i].cons[k], sizeof(BoneConstraint)) == 0;
    }
    CHECK(now == total && same && s->rig.ocon_count == ocons && g_mcp_undos == steps, "recusada não muda nada: %.200s", args);
}

#define MCP_T_LEG                                                                                                      \
    "{\"armature\":\"Perna\",\"create\":true,\"bones\":["                                                              \
    "{\"name\":\"coxa\",\"head\":[0,0,2],\"tail\":[0,0.2,1]},"                                                         \
    "{\"name\":\"canela\",\"head\":[0,0.2,1],\"tail\":[0,0,0],\"parent\":\"coxa\",\"connected\":true},"                \
    "{\"name\":\"alvo\",\"head\":[0,0,0],\"tail\":[0,0.3,0],\"deform\":false},"                                        \
    "{\"name\":\"polo\",\"head\":[0,2,1],\"tail\":[0,2.3,1],\"deform\":false},"                                        \
    "{\"name\":\"livre\",\"head\":[2,0,0],\"tail\":[2,0,1]},"                                                          \
    "{\"name\":\"guia\",\"head\":[3,0,0],\"tail\":[3,0,1]}]}"

static void test_mcp_ik(void) {
    printf("MCP: S6 IK (a ponta chega ao alvo, polo, desfazer, ciclo, recusas)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_LEG, &e));
    int arm = mcp_t_find(&s, "Perna");
    CHECK(!e && arm >= 0, "a perna");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }
    int ai = s.objects[arm].armature;
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"alvo\":{\"location\":[0,0.3,0]}}}", &e));
    vec3 target = mcp_t_posed_head(&s, arm, "alvo");
    CHECK(mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), target) > 0.25f, "sem IK a ponta fica longe do alvo");

    Armature before;
    CHECK(armature_copy(&before, &s.armatures[ai]), "cópia do desfazer");
    g_mcp_undos = 0;
    mcp_t_has(&h, "IK", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\",\"target_bone\":\"alvo\",\"chain\":2,"
              "\"iterations\":500}]}",
              (const char* const[]){ "\"bone\":\"canela\"", "\"type\":\"IK\"", "\"name\":\"IK\"", "\"target_bone\":\"alvo\"", "\"chain\":2",
                                     NULL });
    CHECK(g_mcp_undos == 1, "1 passo (%d)", g_mcp_undos);
    float err = mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), target);
    printf("  erro da ponta ao alvo: %g m\n", err);
    CHECK(err < 2e-3f, "a ponta chega ao alvo: %g m", err);
    // moving the target moves the tip
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"alvo\":{\"location\":[0.3,0.2,0.4]}}}", &e));
    target = mcp_t_posed_head(&s, arm, "alvo");
    err = mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), target);
    printf("  erro da ponta ao alvo movido: %g m\n", err);
    CHECK(err < 2e-3f && mcp_t_dist(target, v3(0, 0, 0)) > 0.3f, "e segue o alvo movido: %g m", err);

    // undo: the whole armature comes back, without the constraint, and the leg is the FK one again
    armature_free(&s.armatures[ai]);
    CHECK(armature_copy(&s.armatures[ai], &before), "desfeito");
    armature_free(&before);
    rig_touch(&s);
    armature_update(&s.armatures[ai]);
    rig_evaluate(&s);
    CHECK(mcp_t_bone(&s.armatures[ai], "canela")->con_count == 0 &&
              mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), v3(0, 0, 0)) < 1e-5f,
          "desfazer tira o IK e a perna volta");

    // the pole turns the knee: the knee keeps the same angle to the pole wherever it goes, and pole_angle turns it
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"alvo\":{\"location\":[0,0,0.5]}}}", &e));
    mcp_t_has(&h, "IK com polo", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\",\"name\":\"Pé\",\"target_bone\":\"alvo\",\"chain\":2,"
              "\"iterations\":500,\"pole_bone\":\"polo\",\"pole_angle\":90}]}",
              (const char* const[]){ "\"name\":\"Pé\"", "\"pole_bone\":\"polo\"", "\"pole_angle\":90", NULL });
    float at0 = mcp_t_knee_to_pole(&s, arm);
    float y0 = mcp_t_posed_head(&s, arm, "canela").y;
    err = mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), mcp_t_posed_head(&s, arm, "alvo"));
    CHECK(err < 2e-3f, "com polo a ponta ainda chega: %g m", err);
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"polo\":{\"location\":[0,-4,0]}}}", &e));
    float at1 = mcp_t_knee_to_pole(&s, arm);
    float y1 = mcp_t_posed_head(&s, arm, "canela").y;
    printf("  joelho x polo: %.2f e %.2f graus; joelho em y %.3f e %.3f\n", at0, at1, y0, y1);
    CHECK(y0 > 0.1f && y1 < -0.1f && fabsf(at1 - at0) < 2.0f && fabsf(at0) < 2.0f, "o joelho segue o polo: %g %g", at0, at1);
    mcp_t_has(&h, "outro ângulo", "constraints", "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"pole_angle\":0}}}",
              (const char* const[]){ "\"pole_angle\":0", NULL });
    float turned = mcp_t_knee_to_pole(&s, arm);
    CHECK(fabsf(fabsf(turned - at1) - 90.0f) < 2.0f, "pole_angle gira o joelho 90 graus: %g -> %g", at1, turned);

    // a cycle is refused: the target follows the bone that reaches for it
    CHECK(rig_cycle_count(&s) == 0, "sem ciclo");
    mcp_t_cons_refused(&h, arm,
                       "{\"object\":\"Perna\",\"bone\":\"alvo\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_bone\":\"canela\"}]}",
                       "cycle");
    rig_evaluate(&s);
    err = mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), mcp_t_posed_head(&s, arm, "alvo"));
    CHECK(rig_cycle_count(&s) == 0 && err < 2e-3f, "depois da recusa o IK segue funcionando: %g", err);
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"alvo\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_bone\":\"alvo\"}]}",
                       "itself");

    // set and remove by name
    mcp_t_has(&h, "influência 0", "constraints", "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"influence\":0}}}",
              (const char* const[]){ "\"influence\":0", NULL });
    CHECK(mcp_t_dist(mcp_t_posed_tail(&s, arm, "canela"), mcp_t_posed_head(&s, arm, "alvo")) > 0.2f, "sem influência não alcança");

    // errors that teach, all atomic
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\"}", "add, set, remove or apply");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"nada\",\"remove\":[\"IK\"]}", "get_bones");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"remove\":[\"IK\"]}", "\"Pé\"");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"MAGIC\"}]}", "COPY_ROTATION");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\"}]}", "target_bone");
    mcp_t_cons_refused(&h, arm,
                       "{\"object\":\"Perna\",\"bone\":\"livre\",\"add\":[{\"type\":\"IK\",\"target_bone\":\"alvo\"},"
                       "{\"type\":\"COPY_ROTATION\",\"target_bone\":\"nada\"}]}",
                       "add[1]");
    mcp_t_cons_refused(&h, arm,
                       "{\"object\":\"Perna\",\"bone\":\"livre\",\"add\":[{\"type\":\"COPY_ROTATION\",\"target_bone\":\"guia\",\"chain\":2}]}",
                       "IK");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"pole_bone\":\"nada\"}}}", "nada");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"influence\":2}}}", "0 to 1");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"chain\":1.5}}}", "chain");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"type\":\"IK\"}}}", "type");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"chian\":2}}}", "chian");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"set\":{\"Pé\":{\"chain\":2}},\"remove\":[\"Pé\"]}", "one of");
    mcp_t_cons_refused(&h, arm,
                       "{\"object\":\"Perna\",\"bone\":\"canela\",\"add\":[{\"type\":\"IK\",\"name\":\"Pé\",\"target_bone\":\"alvo\"}]}",
                       "already");
    mcp_t_cons_refused(&h, arm,
                       "{\"object\":\"Perna\",\"bone\":\"livre\",\"add\":[{\"type\":\"LIMIT_ROTATION\",\"min\":[0,0,0],\"max\":[30,0,0]}]}",
                       "axes");
    mcp_t_cons_refused(&h, arm,
                       "{\"object\":\"Perna\",\"bone\":\"livre\",\"add\":[{\"type\":\"LIMIT_ROTATION\",\"axes\":\"X\",\"min\":[40,0,0],"
                       "\"max\":[30,0,0]}]}",
                       "min");

    h.access = MCP_ACCESS_READ;
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Perna\",\"bone\":\"canela\",\"remove\":[\"Pé\"]}", "read only");
    mcp_t_has(&h, "ler", "get_constraints", "{\"object\":\"Perna\",\"bone\":\"canela\"}",
              (const char* const[]){ "\"name\":\"Pé\"", "\"influence\":0", "\"iterations\":500", NULL });
    mcp_t_has(&h, "ler todos os ossos", "get_constraints", "{\"object\":\"Perna\"}",
              (const char* const[]){ "\"bones\":{\"canela\":[", NULL });
    h.access = MCP_ACCESS_EDIT;
    g_mcp_undos = 0;
    mcp_t_has(&h, "remover", "constraints", "{\"object\":\"Perna\",\"bone\":\"canela\",\"remove\":[\"Pé\"]}",
              (const char* const[]){ "\"constraints\":[]", NULL });
    CHECK(mcp_t_bone(&s.armatures[ai], "canela")->con_count == 0 && g_mcp_undos == 1, "removido, 1 passo");
    scene_clear(&s);
}

static void test_mcp_constraint_types(void) {
    printf("MCP: S6 restrições de osso (limite, copiar, apontar, esticar, filho) e de objeto\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_bones", MCP_T_LEG, &e));
    int arm = mcp_t_find(&s, "Perna");
    CHECK(!e && arm >= 0, "o armature");
    if (arm < 0) {
        scene_clear(&s);
        return;
    }

    // limit rotation in degrees: a 90 degree pose is held at 30
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"livre\":{\"rotation_euler\":[90,0,0]}}}", &e));
    mcp_t_has(&h, "limitar rotação", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"livre\",\"add\":[{\"type\":\"LIMIT_ROTATION\",\"axes\":\"X\",\"min\":[-10,0,0],"
              "\"max\":[30,0,0],\"owner_space\":\"LOCAL\"}]}",
              (const char* const[]){ "\"axes\":\"X\"", "\"max\":[30,0,0]", "\"min\":[-10,0,0]", "\"owner_space\":\"LOCAL\"", NULL });
    vec3 d = v3_norm(v3_sub(mcp_t_posed_tail(&s, arm, "livre"), mcp_t_posed_head(&s, arm, "livre")));
    float angle = acosf(clampf(d.z, -1.0f, 1.0f)) * 180.0f / TL_PI;
    CHECK(fabsf(angle - 30.0f) < 0.01f, "preso em 30 graus: %g", angle);

    // copy rotation: "guia" takes livre's direction
    mcp_t_has(&h, "copiar rotação", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"guia\",\"add\":[{\"type\":\"COPY_ROTATION\",\"target_bone\":\"livre\"}]}",
              (const char* const[]){ "\"type\":\"COPY_ROTATION\"", "\"axes\":\"XYZ\"", NULL });
    vec3 g = v3_norm(v3_sub(mcp_t_posed_tail(&s, arm, "guia"), mcp_t_posed_head(&s, arm, "guia")));
    CHECK(mcp_t_dist(g, d) < 1e-4f, "a mesma direção: %g", mcp_t_dist(g, d));

    // damped track: guia points at alvo
    mcp_t_has(&h, "apontar", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"guia\",\"remove\":[\"Copy Rotation\"],\"add\":[{\"type\":\"DAMPED_TRACK\","
              "\"target_bone\":\"alvo\",\"track_axis\":\"Y\"}]}",
              (const char* const[]){ "\"type\":\"DAMPED_TRACK\"", "\"track_axis\":\"Y\"", NULL });
    vec3 want = v3_norm(v3_sub(mcp_t_posed_head(&s, arm, "alvo"), mcp_t_posed_head(&s, arm, "guia")));
    g = v3_norm(v3_sub(mcp_t_posed_tail(&s, arm, "guia"), mcp_t_posed_head(&s, arm, "guia")));
    CHECK(mcp_t_dist(g, want) < 1e-4f, "aponta para o alvo: %g", mcp_t_dist(g, want));

    // stretch to: the tip lands on the target
    mcp_t_has(&h, "esticar", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"guia\",\"remove\":[\"Damped Track\"],\"add\":[{\"type\":\"STRETCH_TO\","
              "\"target_bone\":\"alvo\"}]}",
              (const char* const[]){ "\"type\":\"STRETCH_TO\"", NULL });
    float err = mcp_t_dist(mcp_t_posed_tail(&s, arm, "guia"), mcp_t_posed_head(&s, arm, "alvo"));
    CHECK(err < 1e-3f, "a ponta no alvo: %g", err);

    // child of (set inverse by default): nothing moves on adding, then it follows the parent
    vec3 held = mcp_t_posed_head(&s, arm, "polo");
    mcp_t_has(&h, "filho de", "constraints",
              "{\"object\":\"Perna\",\"bone\":\"polo\",\"add\":[{\"type\":\"CHILD_OF\",\"target_bone\":\"alvo\"}]}",
              (const char* const[]){ "\"type\":\"CHILD_OF\"", NULL });
    CHECK(mcp_t_dist(mcp_t_posed_head(&s, arm, "polo"), held) < 1e-5f, "ao entrar não se move");
    vec3 t0 = mcp_t_posed_head(&s, arm, "alvo");
    free(mcp_t_tool(&h, "set_pose", "{\"armature\":\"Perna\",\"bones\":{\"alvo\":{\"location\":[0,0.25,0]}}}", &e));
    vec3 moved = v3_sub(mcp_t_posed_head(&s, arm, "alvo"), t0);
    CHECK(v3_len(moved) > 0.2f && mcp_t_dist(mcp_t_posed_head(&s, arm, "polo"), v3_add(held, moved)) < 1e-5f, "segue o pai");

    // object constraints
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"Alvo\",\"location\":[4,5,6]}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Caixa\",\"location\":[1,0,0]}", &e));
    int box = mcp_t_find(&s, "Caixa");
    CHECK(box >= 0 && mcp_t_find(&s, "Alvo") >= 0, "a caixa e o alvo");
    if (box < 0) {
        scene_clear(&s);
        return;
    }
    RigData before;
    CHECK(rig_data_copy(&before, &s.rig), "cópia do desfazer");
    g_mcp_undos = 0;
    mcp_t_has(&h, "copiar posição no objeto", "constraints",
              "{\"object\":\"Caixa\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_object\":\"Alvo\"}]}",
              (const char* const[]){ "\"object\":\"Caixa\"", "\"target_object\":\"Alvo\"", NULL });
    scene_update_world(&s);
    mat4 w = object_matrix(&s.objects[box]);
    CHECK(mcp_t_dist(v3(w.m[12], w.m[13], w.m[14]), v3(4, 5, 6)) < 1e-5f && g_mcp_undos == 1, "a caixa no alvo: %g %g %g", w.m[12],
          w.m[13], w.m[14]);
    uint32_t failed_revision = s.rig.revision;
    rig_data_free(&s.rig);
    CHECK(rig_data_copy(&s.rig, &before), "desfeito");
    rig_data_free(&before);
    s.rig.revision = failed_revision;
    rig_touch(&s);
    scene_update_world(&s);
    w = object_matrix(&s.objects[box]);
    CHECK(s.rig.ocon_count == 0 && mcp_t_dist(v3(w.m[12], w.m[13], w.m[14]), v3(1, 0, 0)) < 1e-5f, "desfazer volta a caixa");

    // apply: the effect goes into the object's transform
    free(mcp_t_tool(&h, "constraints", "{\"object\":\"Caixa\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_object\":\"Alvo\"}]}", &e));
    mcp_t_has(&h, "aplicar", "constraints", "{\"object\":\"Caixa\",\"apply\":[\"Copy Location\"]}",
              (const char* const[]){ "\"constraints\":[]", NULL });
    CHECK(s.rig.ocon_count == 0 && mcp_t_dist(s.objects[box].loc, v3(4, 5, 6)) < 1e-5f, "aplicado na posição");

    // a cycle between two objects
    free(mcp_t_tool(&h, "constraints", "{\"object\":\"Caixa\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_object\":\"Alvo\"}]}", &e));
    CHECK(!e && s.rig.ocon_count == 1 && rig_cycle_count(&s) == 0, "a caixa segue o alvo (%d restricoes, %d ciclos)", s.rig.ocon_count, rig_cycle_count(&s));
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Alvo\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_object\":\"Caixa\"}]}", "cycle");
    CHECK(rig_cycle_count(&s) == 0, "sem ciclo depois da recusa");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Caixa\",\"add\":[{\"type\":\"IK\",\"target_object\":\"Alvo\"}]}", "bone");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Caixa\",\"add\":[{\"type\":\"COPY_ROTATION\",\"target_bone\":\"alvo\"}]}",
                       "target_object");
    mcp_t_cons_refused(&h, arm, "{\"object\":\"Caixa\",\"add\":[{\"type\":\"COPY_ROTATION\",\"target_object\":\"Fantasma\"}]}",
                       "Fantasma");
    // an object follows a bone of an armature
    mcp_t_has(&h, "objeto no osso", "constraints",
              "{\"object\":\"Alvo\",\"add\":[{\"type\":\"COPY_LOCATION\",\"target_object\":\"Perna\",\"target_bone\":\"alvo\"}]}",
              (const char* const[]){ "\"target_bone\":\"alvo\"", NULL });
    scene_update_world(&s);
    w = object_matrix(&s.objects[box]);
    CHECK(mcp_t_dist(v3(w.m[12], w.m[13], w.m[14]), mcp_t_posed_head(&s, arm, "alvo")) < 1e-5f, "a caixa segue em cadeia o osso");
    scene_clear(&s);
}

// Regression (found by S6): the object constraints are read as one run per object in the objects' order; a constraint
// added to a later object first used to be given to the wrong object.
static void test_mcp_ocon_order(void) {
    printf("Restrições de objeto: a ordem em que são postas não troca os donos\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"T\",\"location\":[4,5,6]}", NULL));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"A\",\"location\":[1,0,0]}", NULL));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"B\",\"location\":[2,0,0]}", NULL));
    int t = mcp_t_find(&s, "T"), a = mcp_t_find(&s, "A"), b = mcp_t_find(&s, "B");
    CHECK(t >= 0 && a > t && b > a, "os três, nesta ordem");
    if (t < 0 || a < 0 || b < 0) {
        scene_clear(&s);
        return;
    }
    for (int turn = 0; turn < 2; turn++) {
        // turn 0: added B then A; turn 1: the stored order of an older file (B's before A's) given to the evaluation
        if (!turn) {
            int ib = rig_ocon_add(&s, b, CON_COPY_LOCATION);
            CHECK(ib >= 0, "a restrição de B");
            snprintf(s.rig.ocons[ib].c.target_obj, sizeof s.rig.ocons[ib].c.target_obj, "T");
            int ia = rig_ocon_add(&s, a, CON_COPY_SCALE);
            CHECK(ia >= 0 && s.rig.ocons[ia].object == a, "o índice devolvido é o da de A");
            snprintf(s.rig.ocons[ia].c.target_obj, sizeof s.rig.ocons[ia].c.target_obj, "T");
        } else if (s.rig.ocon_count == 2 && s.rig.ocons[0].object == a) {
            ObjConstraint keep = s.rig.ocons[0];
            s.rig.ocons[0] = s.rig.ocons[1];
            s.rig.ocons[1] = keep;
        }
        rig_touch(&s);
        scene_update_world(&s);
        mat4 wa = object_matrix(&s.objects[a]), wb = object_matrix(&s.objects[b]);
        CHECK(mcp_t_dist(v3(wb.m[12], wb.m[13], wb.m[14]), v3(4, 5, 6)) < 1e-5f &&
                  mcp_t_dist(v3(wa.m[12], wa.m[13], wa.m[14]), v3(1, 0, 0)) < 1e-5f,
              "volta %d: B em T (%g %g %g) e A no lugar (%g %g %g)", turn, wb.m[12], wb.m[13], wb.m[14], wa.m[12], wa.m[13], wa.m[14]);
    }
    scene_clear(&s);
}

static void test_mcp_rig_all(void) {
    test_mcp_ocon_order();
    test_mcp_ik();
    test_mcp_constraint_types();
    test_mcp_rig_helpers();
    test_mcp_weights_mirror();
    test_mcp_weights();
    test_mcp_weights_pages();
    test_mcp_set_pose();
    test_mcp_create_bones();
    test_mcp_bones_world();
    test_mcp_bind_auto();
    test_mcp_bind_other();
    test_mcp_bind_pending();
}

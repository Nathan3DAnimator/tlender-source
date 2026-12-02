// MCP tests of object_op (tlender_tests mcp-object): duplicate, join, separate, origin and apply_transform, with the
// undo of each one. Included by test_core.c after test_mcp_view.c and test_mcp_mesh.c.

// One state with what app.c's undo_capture keeps of everything object_op touches: the objects and the active one, every
// mesh (undo_meshes_capture), the modifier stacks, the collections and the rig data. Restored as undo_apply does.
typedef struct McpTObjState {
    int object_count, active, mesh_cap;
    Object* objects;
    MeshSnap** meshes;
    ModStack mods;
    SceneCollections colls;
    RigData rig;
} McpTObjState;

static McpTObjState* mcp_t_obj_state(const Scene* s) {
    McpTObjState* u = calloc(1, sizeof *u);
    u->object_count = s->object_count;
    u->active = s->active;
    u->mesh_cap = s->mesh_cap;
    u->objects = malloc(sizeof *u->objects * (size_t)(s->object_count + 1));
    memcpy(u->objects, s->objects, sizeof *u->objects * (size_t)s->object_count);
    u->meshes = calloc((size_t)s->mesh_cap + 1, sizeof *u->meshes);
    CHECK(undo_meshes_capture(u->meshes, s->meshes, s->mesh_cap, NULL, 0), "a captura das malhas do desfazer");
    CHECK(modstack_copy(&u->mods, &s->mods) && colls_copy(&u->colls, &s->colls) && rig_data_copy(&u->rig, &s->rig), "a captura do resto");
    return u;
}

static void mcp_t_obj_restore(Scene* s, const McpTObjState* u) {
    for (int i = 0; i < s->mesh_cap; i++) {
        if (!s->meshes[i].used || (i < u->mesh_cap && u->meshes[i])) continue;
        mesh_free(&s->meshes[i]);
    }
    scene_reserve_objects(s, u->object_count);
    memcpy(s->objects, u->objects, sizeof *u->objects * (size_t)u->object_count);
    s->object_count = u->object_count;
    s->active = u->active;
    for (int i = 0; i < u->mesh_cap; i++) {
        if (!u->meshes[i]) continue;
        if (!s->meshes[i].used) mesh_reset(&s->meshes[i]);
        CHECK(mesh_snap_restore(&s->meshes[i], u->meshes[i]) >= 0, "restaurar a malha %d", i);
    }
    rig_data_free(&s->rig);
    rig_data_copy(&s->rig, &u->rig);
    modstack_free(&s->mods);
    modstack_copy(&s->mods, &u->mods);
    colls_free(&s->colls);
    colls_copy(&s->colls, &u->colls);
    scene_colls_update(s);
    scene_evaluate(s, -1);
}

static void mcp_t_obj_state_free(McpTObjState* u) {
    for (int i = 0; i < u->mesh_cap; i++) mesh_snap_free(u->meshes[i]);
    free(u->meshes);
    free(u->objects);
    modstack_free(&u->mods);
    colls_free(&u->colls);
    rig_data_free(&u->rig);
    free(u);
}

// The whole of what a call may change, as one number: each object (name, type, transform, parent, mesh) and each used
// mesh (its data and users).
static uint64_t mcp_t_obj_hash(const Scene* s) {
    uint64_t h = 1469598103934665603ull;
#define MIX(p, bytes)                                                                       \
    for (size_t k_ = 0; (p) && k_ < (size_t)(bytes); k_++)                                  \
        h = (h ^ ((const uint8_t*)(p))[k_]) * 1099511628211ull
    MIX(&s->object_count, sizeof s->object_count);
    MIX(&s->active, sizeof s->active);
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        MIX(o->name, strlen(o->name));
        MIX(&o->type, sizeof o->type);
        MIX(&o->loc, sizeof o->loc);
        MIX(&o->rot, sizeof o->rot);
        MIX(&o->scale, sizeof o->scale);
        MIX(&o->parent, sizeof o->parent);
        MIX(&o->parent_inv, sizeof o->parent_inv);
        MIX(&o->mesh, sizeof o->mesh);
        MIX(&o->selected, sizeof o->selected);
        MIX(&o->slot_count, sizeof o->slot_count);
    }
    for (int i = 0; i < s->mesh_cap; i++) {
        if (!s->meshes[i].used) continue;
        uint64_t mh = mcp_t_mesh_hash(&s->meshes[i]);
        MIX(&i, sizeof i);
        MIX(&mh, sizeof mh);
        MIX(&s->meshes[i].refcount, sizeof s->meshes[i].refcount);
    }
    MIX(&s->mods.count, sizeof s->mods.count);
    MIX(&s->colls.count, sizeof s->colls.count);
#undef MIX
    return h;
}

// The call succeeds as exactly one undo step, and the undo (the app's capture) brings back everything.
static char* mcp_t_objop(McpHost* h, const char* args, const char* what) {
    Scene* s = h->scene;
    McpTObjState* before = mcp_t_obj_state(s);
    uint64_t was = mcp_t_obj_hash(s);
    int undos = g_mcp_undos;
    bool e = false;
    char* t = mcp_t_tool(h, "object_op", args, &e);
    CHECK(!e && g_mcp_undos == undos + 1, "%s: um passo (%d): %s", what, g_mcp_undos - undos, t);
    McpTObjState* after = mcp_t_obj_state(s);
    uint64_t now = mcp_t_obj_hash(s);
    mcp_t_obj_restore(s, before);
    CHECK(mcp_t_obj_hash(s) == was, "%s: o desfazer volta tudo", what);
    mcp_t_obj_restore(s, after);
    CHECK(mcp_t_obj_hash(s) == now, "%s: o refazer também", what);
    for (int i = 0; i < s->mesh_cap; i++) {
        char why[200] = "";
        if (s->meshes[i].used) CHECK(mcp_mesh_check(&s->meshes[i], why, sizeof why), "%s: a malha %d inteira %s", what, i, why);
    }
    mcp_t_obj_state_free(before);
    mcp_t_obj_state_free(after);
    return t;
}

static void mcp_t_objop_refused(McpHost* h, const char* args, const char* words) {
    uint64_t was = mcp_t_obj_hash(h->scene);
    mcp_t_nothing(h, "object_op", args, words);
    CHECK(mcp_t_obj_hash(h->scene) == was, "object_op %s: nada mudou", args);
}

static void mcp_t_make(McpHost* h, const char* tool, const char* args) {
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    CHECK(!e, "%s %s: %s", tool, args, t);
    free(t);
}

static int g_mcp_freed[64], g_mcp_freed_count;
static Scene* g_mcp_freed_scene;
static void mcp_t_free_mesh(void* app, int mesh) { // as app_mcp.c: the GPU buffers would go first
    (void)app;
    if (g_mcp_freed_count < 64) g_mcp_freed[g_mcp_freed_count++] = mesh;
    mesh_free(&g_mcp_freed_scene->meshes[mesh]);
}

static void test_mcp_object_duplicate(void) {
    printf("MCP: object_op duplicate (S3)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    const McpToolInfo* info = mcp_tool_find("object_op");
    CHECK(info && info->edits && info->destructive && strstr(info->input_schema, "\"separate\""), "a ferramenta object_op");
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"A\",\"location\":[1,2,3]}");
    mcp_t_make(&h, "create_object", "{\"type\":\"empty\",\"name\":\"B\"}");
    h.access = MCP_ACCESS_READ;
    bool e = false;
    char* t = mcp_t_tool(&h, "object_op", "{\"op\":\"duplicate\",\"objects\":[\"A\"]}", &e);
    CHECK(e && s.object_count == 2, "no acesso só de leitura: recusada: %s", t);
    free(t);
    h.access = MCP_ACCESS_EDIT;
    // the new names come back in the order asked, not the scene's
    t = mcp_t_objop(&h, "{\"op\":\"duplicate\",\"objects\":[\"B\",\"A\"]}", "duplicar dois");
    CHECK(strstr(t, "\"objects\":[\"B.001\",\"A.001\"]"), "os nomes novos na ordem pedida: %s", t);
    free(t);
    int a = mcp_t_find(&s, "A"), a1 = mcp_t_find(&s, "A.001"), b = mcp_t_find(&s, "B");
    CHECK(a >= 0 && a1 >= 0 && b >= 0 && s.objects[a].mesh != s.objects[a1].mesh && s.meshes[s.objects[a1].mesh].refcount == 1 &&
              s.objects[a1].selected && !s.objects[a].selected && s.objects[a1].loc.z == 3.0f,
          "a cópia tem a própria malha, está selecionada e no mesmo lugar");
    t = mcp_t_objop(&h, "{\"op\":\"duplicate\",\"objects\":\"A\",\"linked\":true}", "duplicar ligado");
    CHECK(strstr(t, "\"objects\":[\"A.002\"]"), "um nome só como texto: %s", t);
    free(t);
    a = mcp_t_find(&s, "A");
    int a2 = mcp_t_find(&s, "A.002");
    CHECK(a2 >= 0 && s.objects[a].mesh == s.objects[a2].mesh && s.meshes[s.objects[a].mesh].refcount == 2, "linked: a mesma malha, 2 usuários");
    mcp_t_objop_refused(&h, "{\"op\":\"duplicate\"}", "objects");
    mcp_t_objop_refused(&h, "{\"op\":\"duplicate\",\"objects\":[\"A\",\"Fantasma\"]}", "list_objects");
    mcp_t_objop_refused(&h, "{\"op\":\"duplicate\",\"objects\":[\"A\",\"A\"]}", "twice");
    mcp_t_objop_refused(&h, "{\"op\":\"duplicate\",\"objects\":[\"A\",7]}", "names");
    mcp_t_objop_refused(&h, "{\"op\":\"clonar\",\"objects\":[\"A\"]}", "apply_transform");
    mcp_t_objop_refused(&h, "{\"objects\":[\"A\"]}", "duplicate");
    mcp_t_objop_refused(&h, "{\"op\":\"duplicate\",\"objects\":[\"A\"],\"mode\":\"loose\"}", "separate");
    scene_clear(&s);
}

static void test_mcp_object_join(void) {
    printf("MCP: object_op join (S3)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Base\"}");
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Topo\",\"location\":[0,0,3]}");
    mcp_t_make(&h, "create_object", "{\"type\":\"empty\",\"name\":\"Filho\",\"location\":[5,0,0],\"parent\":\"Topo\"}");
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Outro\",\"location\":[9,0,0]}");
    mcp_t_make(&h, "add_modifier", "{\"object\":\"Topo\",\"type\":\"MIRROR\"}");
    g_mcp_freed_count = 0;
    g_mcp_freed_scene = &s;
    h.free_mesh = mcp_t_free_mesh;
    int top = mcp_t_find(&s, "Topo"), top_mesh = top >= 0 ? s.objects[top].mesh : -1;
    int outro = mcp_t_find(&s, "Outro");
    if (outro >= 0) s.objects[outro].selected = true; // a selection from before must not go along
    vec3 child_at = v3(0, 0, 0);
    scene_update_world(&s);
    int kid = mcp_t_find(&s, "Filho");
    if (kid >= 0) child_at = object_world_pos(&s.objects[kid]);
    char* t = mcp_t_objop(&h, "{\"op\":\"join\",\"objects\":[\"Base\",\"Topo\"]}", "juntar");
    CHECK(strstr(t, "\"objects\":[\"Base\"]") && strstr(t, "\"removed\":[\"Topo\"]") && strstr(t, "\"vertices\":16") &&
              strstr(t, "modifiers of \\\"Topo\\\""),
          "a resposta: o que ficou, o que saiu e o aviso dos modificadores: %s", t);
    free(t);
    int base = mcp_t_find(&s, "Base");
    CHECK(base >= 0 && mcp_t_find(&s, "Topo") < 0 && mcp_t_find(&s, "Outro") >= 0 && s.object_count == 3, "um objeto a menos, o Outro fica");
    if (base >= 0) {
        const Mesh* m = &s.meshes[s.objects[base].mesh];
        CHECK(m->vert_count == 16 && m->face_count == 12 && fabsf(m->bmax.z - 4.0f) < 1e-5f && fabsf(m->bmin.z + 1.0f) < 1e-5f,
              "16 vértices, as posições no espaço do alvo");
        CHECK(s.active == base && s.objects[base].selected, "o alvo ativo");
    }
    kid = mcp_t_find(&s, "Filho");
    scene_update_world(&s);
    CHECK(kid >= 0 && s.objects[kid].parent == base && v3_len(v3_sub(object_world_pos(&s.objects[kid]), child_at)) < 1e-4f,
          "o filho vai para o alvo sem sair do lugar");
    CHECK(g_mcp_freed_count == 1 && g_mcp_freed[0] == top_mesh && !s.meshes[top_mesh].used, "o host liberou o slot de malha (%d)", g_mcp_freed_count);
    // into: which one stays; without the hook the tool frees the slot itself
    h.free_mesh = NULL;
    outro = mcp_t_find(&s, "Outro");
    int outro_mesh = outro >= 0 ? s.objects[outro].mesh : -1;
    t = mcp_t_objop(&h, "{\"op\":\"join\",\"objects\":[\"Outro\",\"Base\"],\"into\":\"Base\"}", "juntar com into");
    CHECK(strstr(t, "\"objects\":[\"Base\"]") && strstr(t, "\"removed\":[\"Outro\"]") && strstr(t, "\"vertices\":24"), "into: %s", t);
    free(t);
    CHECK(outro_mesh >= 0 && !s.meshes[outro_mesh].used, "sem gancho: o slot é liberado");
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Novo\"}");
    mcp_t_make(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\"}");
    mcp_t_objop_refused(&h, "{\"op\":\"join\",\"objects\":[\"Base\"]}", "2 or more");
    mcp_t_objop_refused(&h, "{\"op\":\"join\",\"objects\":[\"Base\",\"Cam\"]}", "mesh");
    mcp_t_objop_refused(&h, "{\"op\":\"join\",\"objects\":[\"Base\",\"Novo\"],\"into\":\"Cam\"}", "into");
    char err[200] = "";
    int novo = mcp_t_find(&s, "Novo");
    CHECK(novo >= 0 && multires_subdivide(&s.meshes[s.objects[novo].mesh], 0, err, sizeof err), "Multires: %s", err);
    mcp_t_objop_refused(&h, "{\"op\":\"join\",\"objects\":[\"Base\",\"Novo\"]}", "Multires");
    scene_clear(&s);
}

static void test_mcp_object_separate(void) {
    printf("MCP: object_op separate (S3)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    // three loose quads, each with its own material slot
    mcp_t_make(&h, "create_mesh",
               "{\"name\":\"Pecas\",\"verts\":[0,0,0,1,0,0,1,1,0,0,1,0,3,0,0,4,0,0,4,1,0,3,1,0,6,0,0,7,0,0,7,1,0,6,1,0],"
               "\"faces\":[[0,1,2,3],[4,5,6,7],[8,9,10,11]],\"materials\":[0,1,1],\"location\":[0,0,2],\"collection\":\"Kit\"}");
    char* t = mcp_t_objop(&h, "{\"op\":\"separate\",\"objects\":[\"Pecas\"],\"mode\":\"loose\"}", "separar por partes soltas");
    CHECK(strstr(t, "\"objects\":[\"Pecas.00"), "os nomes novos: %s", t);
    free(t);
    int p = mcp_t_find(&s, "Pecas"), p1 = mcp_t_find(&s, "Pecas.001"), p2 = mcp_t_find(&s, "Pecas.002");
    CHECK(s.object_count == 3 && p >= 0 && p1 >= 0 && p2 >= 0, "3 objetos");
    if (p >= 0 && p1 >= 0 && p2 >= 0) {
        int total = 0;
        for (int i = 0; i < 3; i++) {
            const Mesh* m = &s.meshes[s.objects[i].mesh];
            total += (int)m->face_count;
            CHECK(m->vert_count == 4 && m->face_count == 1 && m->refcount == 1 && s.objects[i].loc.z == 2.0f, "peça %d: um quad no mesmo lugar", i);
        }
        CHECK(total == 3 && s.objects[p1].selected && s.objects[p].selected, "nada se perde; todos selecionados");
    }
    mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Pecas\"],\"mode\":\"loose\"}", "one connected piece");
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Cubo\"}");
    mcp_t_make(&h, "mesh_select", "{\"object\":\"Cubo\",\"faces\":[0]}");
    t = mcp_t_objop(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"],\"mode\":\"selected\"}", "separar a seleção");
    CHECK(strstr(t, "\"objects\":[\"Cubo.001\"]"), "um objeto novo: %s", t);
    free(t);
    int c = mcp_t_find(&s, "Cubo"), c1 = mcp_t_find(&s, "Cubo.001");
    CHECK(c >= 0 && c1 >= 0 && s.meshes[s.objects[c].mesh].face_count == 5 && s.meshes[s.objects[c1].mesh].face_count == 1 &&
              s.meshes[s.objects[c1].mesh].vert_count == 4,
          "5 faces ficam, 1 sai");
    mcp_t_make(&h, "mesh_select", "{\"object\":\"Cubo\",\"all\":false}");
    mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"],\"mode\":\"selected\"}", "mesh_select");
    mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"],\"mode\":\"material\"}", "material slot");
    mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"]}", "mode");
    mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"],\"mode\":\"tudo\"}", "mode");
    // the slots
    mcp_t_make(&h, "set_mesh_data", "{\"object\":\"Cubo\",\"materials\":{\"faces\":[0,1],\"slot\":1}}");
    t = mcp_t_objop(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"],\"mode\":\"material\"}", "separar por material");
    free(t);
    // shared data: said how to fix it
    mcp_t_make(&h, "object_op", "{\"op\":\"duplicate\",\"objects\":[\"Cubo\"],\"linked\":true}");
    mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Cubo\"],\"mode\":\"loose\"}", "shared");
    // too many parts for one call: 300 loose triangles
    {
        char* args = malloc(40000);
        size_t n = (size_t)sprintf(args, "{\"name\":\"Muitas\",\"verts\":[");
        for (int i = 0; i < 300; i++) n += (size_t)sprintf(args + n, "%s%d,0,0,%d,1,0,%d,0,1", i ? "," : "", i * 2, i * 2, i * 2);
        n += (size_t)sprintf(args + n, "],\"faces\":[");
        for (int i = 0; i < 300; i++) n += (size_t)sprintf(args + n, "%s[%d,%d,%d]", i ? "," : "", 3 * i, 3 * i + 1, 3 * i + 2);
        sprintf(args + n, "]}");
        mcp_t_make(&h, "create_mesh", args);
        free(args);
        mcp_t_objop_refused(&h, "{\"op\":\"separate\",\"objects\":[\"Muitas\"],\"mode\":\"loose\"}", "256");
    }
    scene_clear(&s);
}

static void test_mcp_object_origin(void) {
    printf("MCP: object_op origin e apply_transform (S3)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    // a unit cube centred at x = 10 in its own space
    mcp_t_make(&h, "create_mesh",
               "{\"name\":\"Longe\",\"verts\":[9,-1,-1,11,-1,-1,11,1,-1,9,1,-1,9,-1,1,11,-1,1,11,1,1,9,1,1],"
               "\"faces\":[[0,3,2,1],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6],[3,0,4,7]]}");
    int o = mcp_t_find(&s, "Longe");
    if (o < 0) {
        CHECK(false, "a malha do teste");
        scene_clear(&s);
        return;
    }
    int mi = s.objects[o].mesh;
    vec3 cursor = s.cursor = v3(7, 7, 7);
    static const char* const kinds[] = { "geometry", "bounds", "mass_surface", "mass_volume" };
    for (int k = 0; k < 4; k++) {
        McpTObjState* start = mcp_t_obj_state(&s);
        char args[120];
        snprintf(args, sizeof args, "{\"op\":\"origin\",\"objects\":[\"Longe\"],\"origin\":\"%s\"}", kinds[k]);
        char* t = mcp_t_objop(&h, args, kinds[k]);
        CHECK(strstr(t, "\"loc\":[10,0,0]") && fabsf(s.objects[o].loc.x - 10.0f) < 1e-4f && fabsf(s.meshes[mi].bmax.x - 1.0f) < 1e-4f &&
                  fabsf(s.meshes[mi].bmin.x + 1.0f) < 1e-4f,
              "%s: a origem no centro, a malha parada no mundo: %s", kinds[k], t);
        free(t);
        mcp_t_obj_restore(&s, start);
        mcp_t_obj_state_free(start);
    }
    char* t = mcp_t_objop(&h, "{\"op\":\"origin\",\"objects\":[\"Longe\"],\"origin\":\"to_point\",\"point\":[9,0,0]}", "origem num ponto");
    CHECK(fabsf(s.objects[o].loc.x - 9.0f) < 1e-5f && fabsf(s.meshes[mi].bmax.x - 2.0f) < 1e-5f && v3_len(v3_sub(s.cursor, cursor)) == 0.0f,
          "to_point, sem mexer no cursor 3D: %s", t);
    free(t);
    t = mcp_t_objop(&h, "{\"op\":\"origin\",\"objects\":[\"Longe\"],\"origin\":\"geometry_to_origin\"}", "geometria para a origem");
    CHECK(fabsf(s.objects[o].loc.x - 9.0f) < 1e-5f && fabsf(s.meshes[mi].bmax.x - 1.0f) < 1e-5f, "a malha vem para a origem: %s", t);
    free(t);
    // apply_transform
    mcp_t_make(&h, "transform_objects", "{\"names\":[\"Longe\"],\"location\":[1,2,3],\"rotation\":[0,0,90],\"scale\":[2,3,4]}");
    McpTObjState* start = mcp_t_obj_state(&s);
    t = mcp_t_objop(&h, "{\"op\":\"apply_transform\",\"objects\":[\"Longe\"],\"parts\":[\"scale\"]}", "aplicar a escala");
    CHECK(s.objects[o].scale.x == 1.0f && s.objects[o].scale.z == 1.0f && s.objects[o].loc.x == 1.0f && fabsf(s.objects[o].rot.z) > 1.0f &&
              fabsf(s.meshes[mi].bmax.z - 4.0f) < 1e-5f,
          "só a escala vai para a malha: %s", t);
    free(t);
    mcp_t_obj_restore(&s, start);
    mcp_t_obj_state_free(start);
    t = mcp_t_objop(&h, "{\"op\":\"apply_transform\",\"objects\":[\"Longe\"]}", "aplicar tudo");
    CHECK(v3_len(s.objects[o].loc) == 0.0f && v3_len(s.objects[o].rot) == 0.0f && s.objects[o].scale.y == 1.0f &&
              fabsf(s.meshes[mi].bmax.z - 7.0f) < 1e-4f,
          "tudo: %s", t);
    free(t);
    // refusals teach the fix, and nothing is half done: the good object stays as it is too
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Alvo\",\"scale\":2}");
    mcp_t_make(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\"}");
    mcp_t_objop_refused(&h, "{\"op\":\"apply_transform\",\"objects\":[\"Alvo\",\"Cam\"]}", "mesh or curve");
    mcp_t_objop_refused(&h, "{\"op\":\"apply_transform\",\"objects\":[\"Alvo\"],\"parts\":[\"tamanho\"]}", "rotation_scale");
    mcp_t_objop_refused(&h, "{\"op\":\"origin\",\"objects\":[\"Alvo\"]}", "geometry");
    mcp_t_objop_refused(&h, "{\"op\":\"origin\",\"objects\":[\"Alvo\"],\"origin\":\"centro\"}", "geometry");
    mcp_t_objop_refused(&h, "{\"op\":\"origin\",\"objects\":[\"Alvo\"],\"origin\":\"to_point\"}", "point");
    mcp_t_objop_refused(&h, "{\"op\":\"origin\",\"objects\":[\"Alvo\"],\"origin\":\"to_point\",\"point\":[1,2]}", "point");
    mcp_t_objop_refused(&h, "{\"op\":\"origin\",\"objects\":[\"Alvo\"],\"origin\":\"geometry\",\"point\":[1,2,3]}", "to_point");
    mcp_t_make(&h, "set_data", "{\"values\":{\"objects[\\\"Alvo\\\"].hide\":true}}");
    mcp_t_objop_refused(&h, "{\"op\":\"apply_transform\",\"objects\":[\"Alvo\"]}", "hidden");
    mcp_t_make(&h, "set_data", "{\"values\":{\"objects[\\\"Alvo\\\"].hide\":false}}");
    mcp_t_make(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"scale\":[1,0,1]}");
    mcp_t_objop_refused(&h, "{\"op\":\"apply_transform\",\"objects\":[\"Alvo\"]}", "scale");
    mcp_t_make(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"scale\":1}");
    mcp_t_make(&h, "object_op", "{\"op\":\"duplicate\",\"objects\":[\"Alvo\"],\"linked\":true}");
    mcp_t_objop_refused(&h, "{\"op\":\"origin\",\"objects\":[\"Alvo\"],\"origin\":\"geometry\"}", "shared");
    scene_clear(&s);
}

static void test_mcp_object_all(void) {
    test_mcp_object_duplicate();
    test_mcp_object_join();
    test_mcp_object_separate();
    test_mcp_object_origin();
}

// --- S4: get_mesh and measure of the evaluated mesh (in mcp-view: test_mcp_view_all calls it) -------------------------

// The "co" of a page of vertices into out (3 per vertex); how many numbers were read.
static uint32_t mcp_t_page_co(const char* text, float* out, uint32_t cap) {
    JsonDoc d;
    char err[200];
    uint32_t n = 0;
    if (!json_parse(text, strlen(text), &d, err, sizeof err)) return 0;
    const JsonValue* co = json_get(&d.root, "co");
    for (; co && n < cap && n < co->count; n++) out[n] = (float)co->items[n].num;
    json_free(&d);
    return n;
}

static void test_mcp_evaluated(void) {
    printf("MCP: a malha avaliada em get_mesh e measure (S4)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    // half a box (x 0..2, open on the mirror plane) + Mirror
    mcp_t_make(&h, "create_mesh",
               "{\"name\":\"Meia\",\"verts\":[0,-1,-1,2,-1,-1,2,1,-1,0,1,-1,0,-1,1,2,-1,1,2,1,1,0,1,1],"
               "\"faces\":[[0,3,2,1],[4,5,6,7],[0,1,5,4],[1,2,6,5],[2,3,7,6]]}");
    mcp_t_make(&h, "add_modifier", "{\"object\":\"Meia\",\"type\":\"MIRROR\"}");
    int obj = mcp_t_find(&s, "Meia");
    if (obj < 0) {
        CHECK(false, "a meia caixa");
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh;
    h.access = MCP_ACCESS_READ; // reading stays in the read only access
    g_mcp_undos = 0;
    uint64_t was = mcp_t_obj_hash(&s);
    mcp_t_has(&h, "a base continua metade", "get_mesh", "{\"object\":\"Meia\"}",
              (const char* const[]){ "\"total\":{\"v\":8,", "\"bounds\":{\"min\":[0,-1,-1],\"max\":[2,1,1]}", NULL });
    bool e = false;
    char* t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true}", &e);
    CHECK(!e && strstr(t, "\"evaluated\":true") && strstr(t, "\"total\":{\"v\":12,\"e\":20,\"f\":10,\"loops\":40}") &&
              strstr(t, "\"bounds\":{\"min\":[-2,-1,-1],\"max\":[2,1,1]}") && !strstr(t, "\"topo\"") && !strstr(t, "\"selected\"") &&
              strstr(t, "\"modifiers\":[\"Mirror\"]"),
          "com o Mirror: os limites dobram, sem topo: %s", t);
    free(t);
    mcp_t_has(&h, "measure avaliado: fechada, o dobro", "measure", "{\"object\":\"Meia\",\"evaluated\":true}",
              (const char* const[]){ "\"evaluated\":true", "\"size\":[4,2,2]", "\"volume\":16,", "\"closed\":true", "\"flipped_edges\":0", NULL });
    t = mcp_t_tool(&h, "measure", "{\"object\":\"Meia\",\"evaluated\":true}", &e);
    CHECK(!e && !strstr(t, "\"topo\"") && !strstr(t, "not applied"), "measure avaliado sem topo e sem a nota: %s", t);
    free(t);
    mcp_t_has(&h, "measure da base ensina o avaliado", "measure", "{\"object\":\"Meia\"}",
              (const char* const[]){ "\"volume\":", "\"topo\":", "evaluated:true", NULL });
    t = mcp_t_tool(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"verts\",\"start\":8}", &e);
    float co[64];
    uint32_t n = !e ? mcp_t_page_co(t, co, 64) : 0;
    CHECK(!e && n == 12 && strstr(t, "\"total\":12") && !strstr(t, "\"topo\""), "a página dos vértices avaliados: %s", t);
    free(t);
    mcp_t_has(&h, "faces avaliadas, com normal", "get_mesh",
              "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"faces\",\"fields\":[\"verts\",\"normal\",\"material\",\"smooth\",\"center\"]}",
              (const char* const[]){ "\"total\":10", "\"evaluated\":true", NULL });
    mcp_t_has(&h, "arestas avaliadas", "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"edges\"}",
              (const char* const[]){ "\"total\":20", NULL });
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"topo\":1}", "base mesh");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"verts\",\"fields\":[\"co\",\"sel\"]}", "leave evaluated out");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"edges\",\"fields\":[\"crease\"]}", "leave evaluated out");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"shape_keys\"}", "leave evaluated out");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":true,\"what\":\"verts\",\"shape_key\":\"x\"}", "leave evaluated out");
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Meia\",\"evaluated\":\"sim\"}", "true or false");
    mcp_t_view_refused(&h, "measure", "{\"object\":\"Meia\",\"evaluated\":1}", "true or false");
    CHECK(!g_mcp_undos && mcp_t_obj_hash(&s) == was && s.meshes[mi].vert_count == 8, "só leem: nada muda, nenhum passo");
    h.access = MCP_ACCESS_EDIT;
    // a change of the base reaches the evaluated mesh at once
    mcp_t_make(&h, "set_mesh_verts", "{\"object\":\"Meia\",\"indices\":[1,2,5,6],\"co\":[1,0,0,1,0,0,1,0,0,1,0,0],\"offset\":true}");
    mcp_t_has(&h, "mover a base move a avaliada", "measure", "{\"object\":\"Meia\",\"evaluated\":true}",
              (const char* const[]){ "\"size\":[6,2,2]", NULL });

    // the armature and the pose: the bound tube's top goes with the posed bone, the base mesh stays
    const uint32_t nu = 8, rings = 9;
    mcp_t_make(&h, "create_bones", MCP_T_BIND_BONES);
    CHECK(mcp_t_cylinder(&h, "Tubo", nu, rings), "o tubo");
    mcp_t_make(&h, "bind_mesh", "{\"mesh\":\"Tubo\",\"armature\":\"Rig\"}");
    char args[200];
    snprintf(args, sizeof args, "{\"object\":\"Tubo\",\"what\":\"verts\",\"start\":%u,\"count\":1,\"evaluated\":true,\"space\":\"world\"}",
             (rings - 1) * nu);
    float rest[3] = { 0 }, posed[3] = { 0 };
    t = mcp_t_tool(&h, "get_mesh", args, &e);
    CHECK(!e && mcp_t_page_co(t, rest, 3) == 3 && fabsf(rest[2] - 2.0f) < 1e-4f, "em repouso o topo está em z 2: %s", t);
    free(t);
    mcp_t_make(&h, "set_pose", "{\"armature\":\"Rig\",\"bones\":{\"cima\":{\"rotation_euler\":[90,0,0]}}}");
    t = mcp_t_tool(&h, "get_mesh", args, &e);
    CHECK(!e && mcp_t_page_co(t, posed, 3) == 3 && v3_len(v3_sub(v3(posed[0], posed[1], posed[2]), v3(rest[0], rest[1], rest[2]))) > 0.9f,
          "posado: o topo anda na avaliada: %s", t);
    free(t);
    mcp_t_has(&h, "a base fica como estava", "get_mesh", "{\"object\":\"Tubo\"}", (const char* const[]){ "\"max\":[", "\"total\":", NULL });
    int tube = mcp_t_find(&s, "Tubo");
    CHECK(tube >= 0 && fabsf(s.meshes[s.objects[tube].mesh].bmax.z - 2.0f) < 1e-5f, "a malha base não mexeu");
    // shape keys count too
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Forma\"}");
    mcp_t_make(&h, "shape_keys", "{\"object\":\"Forma\",\"add\":[{\"name\":\"Alta\",\"offsets\":{\"verts\":[0],\"d\":[0,0,-4]}}]}");
    mcp_t_has(&h, "a shape key conta na avaliada", "measure", "{\"object\":\"Forma\",\"evaluated\":true,\"space\":\"local\"}",
              (const char* const[]){ "\"size\":[2,2,6]", NULL });
    mcp_t_has(&h, "e não na base", "measure", "{\"object\":\"Forma\",\"space\":\"local\"}", (const char* const[]){ "\"size\":[2,2,2]", NULL });

    // the reading limit: an Array that makes more than a million vertices is refused with the way out
    mcp_t_make(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Enorme\"}");
    mcp_t_make(&h, "add_modifier", "{\"object\":\"Enorme\",\"type\":\"ARRAY\",\"settings\":{\"count\":1000}}");
    mcp_t_make(&h, "add_modifier", "{\"object\":\"Enorme\",\"type\":\"ARRAY\",\"name\":\"Outro\",\"settings\":{\"count\":130}}");
    double t0 = tl_time_seconds();
    mcp_t_view_refused(&h, "get_mesh", "{\"object\":\"Enorme\",\"evaluated\":true}", "set_modifier");
    mcp_t_view_refused(&h, "measure", "{\"object\":\"Enorme\",\"evaluated\":true}", "1000000");
    printf("  o limite da malha avaliada (1,04 milhao de vertices, dois Arrays): %.2f s\n", tl_time_seconds() - t0);
    mcp_t_has(&h, "a base dela se lê", "get_mesh", "{\"object\":\"Enorme\"}", (const char* const[]){ "\"total\":{\"v\":8,", NULL });
    scene_clear(&s);
}

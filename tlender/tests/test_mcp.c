// The MCP server and the API reference (mcp.h, api_ref.h; tlender_tests mcp): the reference built from the code and
// its search, the protocol (token, origin, sessions, versions, notifications), the tools on a scene (read only and
// edit access, one undo step per call, materials, modifiers, keys, the Data API, operators) and a real HTTP round trip
// through the server thread. Included by test_core.c.
#include "crashlog.h"
#include "api_ref.h"
#include "mcp.h"
#include "mcp_net.h"
#include "world.h"

static int g_mcp_undos;
static int mcp_t_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}
static void mcp_t_undo(void* app, const char* label) {
    (void)app;
    (void)label;
    g_mcp_undos++;
}

static McpHost mcp_t_host(Scene* s, int access) {
    McpHost h;
    memset(&h, 0, sizeof h);
    h.scene = s;
    h.access = access;
    snprintf(h.token, sizeof h.token, "%s", "segredo-de-teste");
    h.version = "test";
    h.undo_push = mcp_t_undo;
    return h;
}

static McpHttpReq mcp_t_req(const char* method, const char* auth, const char* body) {
    McpHttpReq r;
    memset(&r, 0, sizeof r);
    snprintf(r.method, sizeof r.method, "%s", method);
    snprintf(r.path, sizeof r.path, "/mcp");
    snprintf(r.auth, sizeof r.auth, "%s", auth ? auth : "Bearer segredo-de-teste");
    r.body = (char*)body;
    r.len = body ? strlen(body) : 0;
    return r;
}

// A JSON-RPC call to the protocol directly; the answer's body (malloc'd) and status.
static char* mcp_t_call(McpHost* h, const char* body, int* status) {
    McpHttpReq r = mcp_t_req("POST", NULL, body);
    McpAnswer a;
    int st = mcp_handle(h, &r, &a);
    while (st == MCP_PENDING) st = mcp_resume(h, &a);
    if (status) *status = a.status;
    return a.body;
}

// tools/call with arguments (JSON text) of any size (the request is built on the heap); the text of the result and
// isError.
static char* mcp_t_tool_big(McpHost* h, const char* name, const char* args, bool* is_error) {
    size_t cap = strlen(args ? args : "{}") + strlen(name) + 160;
    char* body = malloc(cap);
    if (!body) return calloc(1, 1);
    snprintf(body, cap, "{\"jsonrpc\":\"2.0\",\"id\":7,\"method\":\"tools/call\",\"params\":{\"name\":\"%s\",\"arguments\":%s}}", name,
             args ? args : "{}");
    int st = 0;
    char* out = mcp_t_call(h, body, &st);
    free(body);
    char* text = NULL;
    if (is_error) *is_error = true;
    JsonDoc d;
    char err[200];
    if (out && json_parse(out, strlen(out), &d, err, sizeof err)) {
        const JsonValue* res = json_get(&d.root, "result");
        const JsonValue* c0 = json_at(json_get(res, "content"), 0);
        const char* t = json_get_str(c0, "text", NULL);
        if (t) {
            size_t n = strlen(t);
            text = malloc(n + 1);
            if (text) memcpy(text, t, n + 1);
        }
        if (is_error) *is_error = json_get_bool(res, "isError", true);
        json_free(&d);
    }
    free(out);
    return text ? text : calloc(1, 1);
}

static char* mcp_t_tool(McpHost* h, const char* name, const char* args, bool* is_error) { return mcp_t_tool_big(h, name, args, is_error); }

static void test_mcp_reference(const char* tmp) {
    printf("MCP: a referência da API gerada do código\n");
    int n = api_ref_count();
    int kinds[API_KIND_COUNT] = { 0 };
    for (int i = 0; i < n; i++) kinds[api_ref_at(i)->kind]++;
    CHECK(n > 800 && kinds[API_TOOL] == mcp_tool_count() && kinds[API_OPERATOR] > 40 && kinds[API_ACTION] > 400 && kinds[API_PROPERTY] > 30 &&
              kinds[API_NODE] > 100 && kinds[API_MODIFIER] > 30 && kinds[API_FORMAT] > 8 && kinds[API_EXAMPLE] >= 6,
          "%d entradas: %d ferramentas, %d operadores, %d ações, %d propriedades, %d nodes, %d modificadores, %d formatos, %d exemplos", n,
          kinds[API_TOOL], kinds[API_OPERATOR], kinds[API_ACTION], kinds[API_PROPERTY], kinds[API_NODE], kinds[API_MODIFIER], kinds[API_FORMAT],
          kinds[API_EXAMPLE]);
    const ApiEntry* add = api_ref_find("object.add");
    const ApiEntry* sub = api_ref_find("SUBSURF");
    const ApiEntry* pr = api_ref_find("ShaderNodeBsdfPrincipled");
    const ApiEntry* grp = api_ref_find("action:FILE_SAVE");
    CHECK(add && strstr(add->detail, "type=cube") && strstr(add->detail, "run_operator"), "object.add com os argumentos e o padrão: %s",
          add ? add->summary : "(nada)");
    CHECK(sub && strstr(sub->detail, "levels="), "SUBSURF com as configurações (nomes do Blender): %.120s", sub ? sub->detail : "(nada)");
    CHECK(pr && strstr(pr->detail, "Base Color(color)") && strstr(pr->detail, "Outputs: BSDF"), "Principled BSDF com as entradas e as saídas");
    CHECK(grp && grp->kind == API_ACTION && strstr(grp->summary, "Ctrl"), "ação do keymap com a tecla: %s", grp ? grp->summary : "(nada)");
    CHECK(api_ref_find("objects[\"Name\"].location") && api_ref_find("objects[\"Name\"].data.energy"), "caminhos da Data API (também a luz)");
    const ApiEntry* found[12];
    int k = api_ref_search("subdivision surface", -1, found, 12);
    bool has_sub = false;
    for (int i = 0; i < k; i++) has_sub |= found[i] == sub;
    CHECK(k > 0 && has_sub, "busca \"subdivision surface\" acha o SUBSURF (%d resultados, 1º %s)", k, k ? found[0]->id : "-");
    k = api_ref_search("noise texture", API_NODE, found, 5);
    CHECK(k > 0 && strstr(found[0]->id, "Noise"), "busca de node: %s", k ? found[0]->id : "-");
    k = api_ref_search("camera viewport picture", API_TOOL, found, 3);
    CHECK(k > 0 && strcmp(found[0]->id, "capture_viewport") == 0, "busca de ferramenta: %s", k ? found[0]->id : "-");
    k = api_ref_search("exportar fbx", -1, found, 12); // accents and Portuguese words don't break it
    bool fbx = false;
    for (int i = 0; i < k; i++) fbx |= strcmp(found[i]->id, "fbx") == 0;
    CHECK(fbx, "busca \"exportar fbx\" acha o formato");
    char* md = api_ref_markdown(-1);
    char* js = api_ref_json();
    JsonDoc d;
    char err[200] = "";
    bool parsed = js && json_parse(js, strlen(js), &d, err, sizeof err);
    CHECK(md && strstr(md, "## MCP tools") && strstr(md, "## Node types") && strstr(md, "- object.add"), "Markdown com as partes");
    CHECK(parsed && (int)json_len(json_get(&d.root, "entries")) == n, "JSON válido com todas as entradas %s", err);
    if (parsed) json_free(&d);
    free(md);
    free(js);
    char dir[1200], path[1300];
    snprintf(dir, sizeof dir, "%s/api", tmp);
    CHECK(api_ref_write_files(dir, err, sizeof err), "tlender_api.md e .json gravados %s", err);
    snprintf(path, sizeof path, "%s/tlender_api.md", dir);
    FILE* f = tl_fopen(path, "rb");
    CHECK(f != NULL, "o arquivo existe");
    if (f) fclose(f);
    // the reference is English whatever the interface's language
    i18n_set_language(LANG_PT_BR);
    api_ref_invalidate();
    const ApiEntry* sel = api_ref_find("object.select_all");
    CHECK(sel && strstr(sel->summary, "Select All") && i18n_language() == LANG_PT_BR, "em inglês com a interface em português: %s",
          sel ? sel->summary : "-");
}

static void test_mcp_tool_list(void) {
    printf("MCP: a lista de ferramentas somando os módulos\n");
    int n = mcp_tool_count();
    bool unique = true, found = true;
    for (int i = 0; i < n; i++) {
        const McpToolInfo* t = mcp_tool_info(i);
        found &= t && mcp_tool_find(t->name) == t;
        for (int k = 0; t && k < i; k++) unique &= strcmp(mcp_tool_info(k)->name, t->name) != 0;
    }
    CHECK(n == 78 && unique && found && !mcp_tool_info(n) && !mcp_tool_info(-1) && !mcp_tool_find("nada"), "%d ferramentas, sem nome repetido", n);
}

static void test_mcp_protocol(void) {
    printf("MCP: o protocolo (token, origem, sessão, versões)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_READ);
    McpAnswer a;
    McpHttpReq r = mcp_t_req("POST", "Bearer errado", "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}");
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 401, "token errado: 401 (%d)", a.status);
    free(a.body);
    r = mcp_t_req("POST", "", "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}");
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 401, "sem token: 401");
    free(a.body);
    r = mcp_t_req("POST", NULL, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}");
    snprintf(r.origin, sizeof r.origin, "https://evil.example.com");
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 403, "página de outro site (Origin): 403");
    free(a.body);
    snprintf(r.origin, sizeof r.origin, "http://localhost:5173");
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 200, "Origin localhost passa");
    free(a.body);
    McpHost none = mcp_t_host(&s, MCP_ACCESS_READ);
    none.token[0] = '\0';
    r = mcp_t_req("POST", "Bearer ", "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}");
    mcp_handle(&none, &r, &a);
    CHECK(a.status == 401, "servidor sem token recusa tudo");
    free(a.body);
    r = mcp_t_req("GET", NULL, NULL);
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 405, "GET: 405 (sem stream SSE)");
    free(a.body);
    // initialize: the version asked, a session, the instructions
    int st = 0;
    char* out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-06-18\",\"capabilities\":{},"
                               "\"clientInfo\":{\"name\":\"teste\",\"version\":\"1\"}}}", &st);
    CHECK(st == 200 && out && strstr(out, "\"protocolVersion\":\"2025-06-18\"") && strstr(out, "\"tools\"") && strstr(out, "search_api"),
          "initialize: a versão pedida, as capacidades e as instruções");
    free(out);
    r = mcp_t_req("POST", NULL, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2099-01-01\"}}");
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 200 && a.body && strstr(a.body, g_mcp_versions[0]) && a.session[0], "versão desconhecida: a mais nova, sessão %s", a.session);
    char session[80];
    snprintf(session, sizeof session, "%s", a.session);
    free(a.body);
    r = mcp_t_req("POST", NULL, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}");
    snprintf(r.session, sizeof r.session, "%s", session);
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 202 && !a.body, "notificação: 202 sem corpo");
    r = mcp_t_req("POST", NULL, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"ping\"}");
    snprintf(r.session, sizeof r.session, "%s", "sessao-que-nao-existe");
    mcp_handle(&h, &r, &a);
    CHECK(a.status == 404, "sessão desconhecida: 404 (o cliente inicia de novo)");
    free(a.body);
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"nada/disso\"}", &st);
    CHECK(out && strstr(out, "-32601"), "método desconhecido: -32601");
    free(out);
    out = mcp_t_call(&h, "{isto não é json", &st);
    CHECK(st == 400 && out && strstr(out, "-32700"), "JSON quebrado: 400 e -32700");
    free(out);
    out = mcp_t_call(&h, "[{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"ping\"}]", &st);
    CHECK(st == 400, "lote recusado (uma mensagem por POST)");
    free(out);
    // tools/list by access
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/list\"}", &st);
    CHECK(out && strstr(out, "\"scene_overview\"") && strstr(out, "\"inputSchema\"") && !strstr(out, "\"create_object\""),
          "só ler: as ferramentas de leitura");
    size_t read_len = out ? strlen(out) : 0;
    free(out);
    h.access = MCP_ACCESS_EDIT;
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/list\"}", &st);
    CHECK(out && strstr(out, "\"create_object\"") && strstr(out, "\"edit_material\"") && !strstr(out, "\"run_python\""),
          "ler e editar: as de edição, sem Python");
    printf("    (tools/list: %zu bytes só leitura, %zu com edição)\n", read_len, out ? strlen(out) : 0);
    free(out);
    h.python = true;
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/list\"}", &st);
    CHECK(out && strstr(out, "\"run_python\""), "Python permitido: run_python aparece");
    free(out);
    // every tool's schema is valid JSON
    bool schemas = true;
    for (int i = 0; i < mcp_tool_count(); i++) {
        JsonDoc d;
        char err[200];
        const char* sch = mcp_tool_info(i)->input_schema;
        bool ok = json_parse(sch, strlen(sch), &d, err, sizeof err);
        if (!ok) printf("    esquema de %s: %s\n", mcp_tool_info(i)->name, err);
        else json_free(&d);
        schemas &= ok;
    }
    CHECK(schemas, "os esquemas das %d ferramentas são JSON válido", mcp_tool_count());
    // resources
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"resources/list\"}", &st);
    CHECK(out && strstr(out, "tlender://api/index") && strstr(out, "tlender://api/nodes"), "resources/list");
    free(out);
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"resources/read\",\"params\":{\"uri\":\"tlender://api/modifiers\"}}", &st);
    CHECK(out && strstr(out, "SUBSURF") && strstr(out, "text/markdown"), "resources/read de uma parte");
    free(out);
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"resources/read\",\"params\":{\"uri\":\"tlender://api/entry/object.add\"}}", &st);
    CHECK(out && strstr(out, "type=cube"), "resources/read de uma entrada (modelo)");
    free(out);
    out = mcp_t_call(&h, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"resources/read\",\"params\":{\"uri\":\"tlender://scene/overview\"}}", &st);
    CHECK(out && strstr(out, "frame"), "resources/read da cena");
    free(out);
    scene_clear(&s);
}

// F0b: scene.render.world_color / world_strength reach the render also in a scene with a World tree (every app scene)
static bool mcp_t_render_pixel(Scene* s, uint8_t rgba[4]) { // the middle pixel of an 8x8 render
    char err[200] = "";
    s->render.res_x = s->render.res_y = 8;
    s->render.res_percent = 100;
    s->render.samples = 1;
    RenderJob* job = render_start(s, 0, err, sizeof err);
    if (!job) return false;
    RenderStatus rs;
    double t0 = tl_time_seconds();
    for (render_get_status(job, &rs); !rs.finished && tl_time_seconds() - t0 < 30.0; render_get_status(job, &rs)) tl_sleep_seconds(0.002);
    uint8_t img[8 * 8 * 4];
    bool ok = rs.finished && rs.width == 8 && rs.height == 8;
    if (ok) {
        ColorView cv = render_color_view(&s->render);
        render_resolve(job, &cv, img);
        memcpy(rgba, img + (4 * 8 + 4) * 4, 4);
    } else render_cancel(job);
    render_free(job);
    return ok;
}

static void test_mcp_world_color(void) {
    printf("MCP: a cor do World pela Data API chega ao render (F0b)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"location\":[0,-8,2],\"rotation\":[80,0,0]}", &e));
    CHECK(world_ensure_tree(&s.world, &s.render), "a cena tem a árvore do World, como no app");
    char* t = mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_color\":[0.8,0,0],\"scene.render.world_strength\":1}}", &e);
    float rgb[3] = { 0 };
    bool k = world_constant_radiance(&s.world, &s.render, rgb);
    CHECK(!e && k && fabsf(rgb[0] - 0.8f) < 1e-5f && rgb[1] < 1e-5f && rgb[2] < 1e-5f, "o render lê a cor nova: %g %g %g (%s)", rgb[0], rgb[1], rgb[2], t);
    free(t);
    uint8_t px[4] = { 0 };
    bool done = mcp_t_render_pixel(&s, px);
    CHECK(done && px[0] > 120 && px[1] < 60 && px[2] < 60, "render 8x8 vermelho: %d %d %d", px[0], px[1], px[2]);
    // one component and the strength alone: the other one stays as the tree renders it
    int bg = world_background_node(s.world.tree);
    s.world.tree->nodes[bg].in[1][0] = 2.0f; // edited in the node editor: RenderSettings does not know
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_color[1]\":0.25}}", &e));
    world_constant_radiance(&s.world, &s.render, rgb);
    CHECK(!e && fabsf(rgb[0] - 1.6f) < 1e-5f && fabsf(rgb[1] - 0.5f) < 1e-5f, "só um componente: a força da árvore fica (%g %g)", rgb[0], rgb[1]);
    s.world.tree->nodes[bg].in[0][2] = 0.5f;
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":4}}", &e));
    world_constant_radiance(&s.world, &s.render, rgb);
    CHECK(!e && fabsf(rgb[0] - 3.2f) < 1e-5f && fabsf(rgb[2] - 2.0f) < 1e-5f && s.render.world_strength == 4.0f,
          "só a força: a cor da árvore fica (%g %g)", rgb[0], rgb[2]);
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":-1}}", &e);
    world_constant_radiance(&s.world, &s.render, rgb);
    CHECK(e && fabsf(rgb[0] - 3.2f) < 1e-5f, "força fora da faixa: recusada, nada muda");
    free(t);
    scene_clear(&s);
}

// A plane whose mesh gets an n x n grid appended: a mesh big enough for the cost of a rebuild to show.
static int mcp_t_grid_object(McpHost* h, const char* name, int n) {
    bool e = false;
    char args[160];
    snprintf(args, sizeof args, "{\"type\":\"plane\",\"name\":\"%s\"}", name);
    free(mcp_t_tool(h, "create_object", args, &e));
    int obj = mcp_t_find(h->scene, name);
    if (e || obj < 0) return -1;
    Mesh* m = &h->scene->meshes[h->scene->objects[obj].mesh];
    uint32_t first = m->vert_count;
    for (int y = 0; y < n; y++)
        for (int x = 0; x < n; x++) mesh_add_vert(m, v3((float)x * 0.01f, (float)y * 0.01f, 1.0f));
    for (int y = 0; y + 1 < n; y++)
        for (int x = 0; x + 1 < n; x++) {
            uint32_t a = first + (uint32_t)(y * n + x);
            uint32_t q[4] = { a, a + 1, a + 1 + (uint32_t)n, a + (uint32_t)n };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
    return obj;
}

// F0c: set_data with many vertices refreshes the mesh once (no rebuild: the topology stays)
static void test_mcp_batch(void) {
    printf("MCP: set_data de 1000 vértices numa chamada atualiza a malha uma vez (F0c)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    int obj = mcp_t_grid_object(&h, "Grade", 101), other = mcp_t_grid_object(&h, "Outra", 4);
    CHECK(obj >= 0 && other >= 0, "as grades");
    if (obj < 0 || other < 0) {
        scene_clear(&s);
        return;
    }
    int mi = s.objects[obj].mesh, oi = s.objects[other].mesh;
    Mesh* m = &s.meshes[mi];
    enum { N = 1000 };
    size_t cap = (size_t)N * 96 + 256, len = 0;
    char* args = malloc(cap);
    if (!args) return;
    len += (size_t)snprintf(args + len, cap - len, "{\"values\":{");
    for (int i = 0; i < N; i++)
        len += (size_t)snprintf(args + len, cap - len, "\"meshes[%d].vertices[%d].co\":[%d,%d,2.5],", mi, i + 4, i % 100, i / 100);
    snprintf(args + len, cap - len, "\"meshes[%d].vertices[0].co[2]\":3}}", oi);
    uint32_t rebuilds = g_mesh_rebuild_count, revision = m->revision, other_revision = s.meshes[oi].revision;
    uint64_t topo = m->topo_stamp;
    g_mcp_undos = 0;
    bool e = false;
    double t0 = tl_time_seconds();
    char* t = mcp_t_tool_big(&h, "set_data", args, &e);
    double dt = tl_time_seconds() - t0;
    printf("    (set_data: %d vértices numa malha de %u em %.3f s, %u reconstruções)\n", N, m->vert_count, dt, g_mesh_rebuild_count - rebuilds);
    bool same = true;
    for (int i = 0; i < N; i++) {
        const vec3* p = &m->co[i + 4];
        same &= p->x == (float)(i % 100) && p->y == (float)(i / 100) && p->z == 2.5f;
    }
    CHECK(!e && !strstr(t, "error") && same && s.meshes[oi].co[0].z == 3.0f, "as mesmas posições escritas, nas duas malhas");
    CHECK(g_mesh_rebuild_count == rebuilds && m->topo_stamp == topo, "0 reconstruções e a topologia igual (%u)", g_mesh_rebuild_count - rebuilds);
    CHECK(m->revision == revision + 1 && s.meshes[oi].revision == other_revision + 1, "uma atualização por malha (%u e %u)", m->revision - revision,
          s.meshes[oi].revision - other_revision);
    CHECK(m->bmax.x >= 99.0f && m->bmax.z >= 2.5f && m->rverts && m->bmax.y >= 9.0f, "limites e o que é desenhado seguiram (%g %g %g)", m->bmax.x,
          m->bmax.y, m->bmax.z);
    CHECK(g_mcp_undos == 1 && dt < 0.5, "um passo de desfazer, %.3f s", dt);
    free(t);
    free(args);
    // a write that fails inside the call writes nothing and the good ones still refresh
    revision = m->revision;
    char two[300];
    snprintf(two, sizeof two, "{\"values\":{\"meshes[%d].vertices[999999].co\":[0,0,0],\"meshes[%d].vertices[1].co\":[7,7,7]}}", mi, mi);
    t = mcp_t_tool(&h, "set_data", two, &e);
    CHECK(!e && strstr(t, "error") && m->co[1].x == 7.0f && m->revision == revision + 1, "índice fora: recusado; o outro vale: %s", t);
    free(t);
    // outside a batch (scripts, the console) the mesh follows at once
    revision = m->revision;
    char path[80], err[200] = "";
    snprintf(path, sizeof path, "meshes[%d].vertices[2].co", mi);
    DataValue v = data_vec3(1, 2, 300);
    CHECK(data_set(&s, path, &v, err, sizeof err) && m->bmax.z == 300.0f && m->revision != revision && data_batch_end(&s) == 0,
          "sem lote: atualiza na hora");
    data_batch_begin(&s);
    data_batch_begin(&s); // ignored
    v = data_vec3(1, 2, 400);
    revision = m->revision;
    CHECK(data_set(&s, path, &v, err, sizeof err) && m->revision == revision && data_batch_end(&s) == 1 && m->bmax.z == 400.0f &&
              data_batch_end(&s) == 0,
          "lote: atualiza no fim");
    scene_clear(&s);
}

// F0d: which mesh is whose (index and users) and the Data API path through the object
static void test_mcp_object_mesh(void) {
    printf("MCP: a malha de cada objeto (F0d)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Solta\"}", &e));
    char* made = mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Caixa\"}", &e);
    int a = mcp_t_find(&s, "Caixa");
    int mi = a >= 0 ? s.objects[a].mesh : -1;
    char want[200];
    snprintf(want, sizeof want, "\"mesh\":{\"index\":%d,\"users\":1,\"vertices\":8,\"edges\":12,\"faces\":6,\"uv\":true,\"shape_keys\":0}", mi);
    CHECK(!e && strstr(made, want), "create_object diz a malha: %s", made);
    free(made);
    free(mcp_t_tool(&h, "run_operator", "{\"operator\":\"object.duplicate\",\"args\":{\"linked\":true}}", &e));
    int b = s.object_count - 1;
    CHECK(!e && b != a && s.objects[b].mesh == mi, "duplicado ligado: a mesma malha");
    snprintf(want, sizeof want, "\"mesh\":{\"index\":%d,\"users\":2,\"vertices\":8,\"edges\":12,\"faces\":6,\"uv\":true,\"shape_keys\":0}", mi);
    char* t = mcp_t_tool(&h, "get_object", "{\"name\":\"Caixa\"}", &e);
    CHECK(!e && strstr(t, want), "get_object: índice e 2 usuários: %s", t);
    free(t);
    t = mcp_t_tool(&h, "list_objects", "{\"name\":\"Caixa\"}", &e);
    const char* first = strstr(t, want);
    CHECK(!e && first && strstr(first + 1, want), "list_objects: os dois com a mesma malha: %s", t);
    free(t);
    // through the object: no need to guess the mesh's index
    char args[300];
    snprintf(args, sizeof args, "{\"values\":{\"objects[\\\"Caixa\\\"].data.vertices[3].co\":[4,5,6]}}");
    uint32_t rebuilds = g_mesh_rebuild_count;
    t = mcp_t_tool(&h, "set_data", args, &e);
    CHECK(!e && !strstr(t, "error") && mi >= 0 && s.meshes[mi].co[3].x == 4.0f && s.meshes[mi].co[3].z == 6.0f && g_mesh_rebuild_count == rebuilds,
          "objects[...].data.vertices[3].co escreve: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_data",
                   "{\"paths\":[\"objects[\\\"Caixa\\\"].data.vertices[3].co\",\"objects[\\\"Caixa\\\"].data.vertex_count\","
                   "\"objects[\\\"Caixa\\\"].data.vertices[8].co\"]}",
                   &e);
    CHECK(!e && strstr(t, "[4,5,6]") && strstr(t, "vertex_count\":8") && strstr(t, "error"), "...e lê; índice 8 de 8 recusado: %s", t);
    free(t);
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"light\",\"name\":\"Luz\"}", &e));
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"objects[\\\"Luz\\\"].data.energy\":9}}", &e);
    CHECK(!e && s.objects[mcp_t_find(&s, "Luz")].light_power_w == 9.0f, "data.energy da luz continua: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_object", "{\"name\":\"Luz\"}", &e);
    CHECK(!e && !strstr(t, "\"mesh\""), "luz não tem malha");
    free(t);
    scene_clear(&s);
}

// A call that must be refused (the words in the answer) with nothing changed: no object, collection or material made,
// no undo step, and the object "Alvo" (when there is one) where it was.
static void mcp_t_nothing(McpHost* h, const char* tool, const char* args, const char* words) {
    Scene* s = h->scene;
    int objects = s->object_count, materials = s->material_count, colls = s->colls.count, undos = g_mcp_undos;
    int a = mcp_t_find(s, "Alvo");
    vec3 loc = v3(0, 0, 0), rot = loc, scl = loc;
    if (a >= 0) loc = s->objects[a].loc, rot = s->objects[a].rot, scl = s->objects[a].scale;
    bool e = false;
    char* t = mcp_t_tool(h, tool, args, &e);
    bool still = a < 0 || (v3_len(v3_sub(loc, s->objects[a].loc)) == 0.0f && v3_len(v3_sub(rot, s->objects[a].rot)) == 0.0f &&
                           v3_len(v3_sub(scl, s->objects[a].scale)) == 0.0f);
    CHECK(e && strstr(t, words) && still && s->object_count == objects && s->material_count == materials && s->colls.count == colls &&
              g_mcp_undos == undos,
          "%s %s recusada, nada muda: %s", tool, args, t);
    free(t);
}

// The object's world axis (0 X, 1 Y, 2 Z) times sign: a camera and a light look along -Z with +Y up.
static vec3 mcp_t_axis(const Scene* s, int obj, int axis, float sign) {
    mat4 m = object_matrix(&s->objects[obj]);
    return v3_norm(v3(sign * m.m[4 * axis], sign * m.m[4 * axis + 1], sign * m.m[4 * axis + 2]));
}

static bool mcp_t_looks_at(const Scene* s, int obj, vec3 target) {
    if (obj < 0) return false;
    vec3 want = v3_norm(v3_sub(target, object_world_pos(&s->objects[obj])));
    return v3_len(v3_sub(mcp_t_axis(s, obj, 2, -1.0f), want)) < 1e-4f;
}

// S1: primitives with parameters, look_at, the wrong shapes of a vector and add_modifier's hints
static void test_mcp_s1_create(void) {
    printf("MCP: primitivas com parâmetros e look_at (S1)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    g_mcp_undos = 0;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"cylinder\",\"name\":\"Tubo\",\"segments\":8,\"radius\":0.5,\"depth\":3}", &e);
    int c = mcp_t_find(&s, "Tubo");
    Mesh* m = c >= 0 ? &s.meshes[s.objects[c].mesh] : NULL;
    CHECK(!e && m && m->vert_count == 16 && m->face_count == 10 && fabsf(m->bmax.x - 0.5f) < 1e-5f && fabsf(m->bmax.z - 1.5f) < 1e-5f &&
              m->refcount == 1 && g_mcp_undos == 1 && strstr(t, "\"vertices\":16"),
          "cilindro de 8 lados como no Blender: 16 vértices, 10 faces, raio e altura: %s", t);
    free(t);
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Bloco\",\"size\":4}", &e));
    c = mcp_t_find(&s, "Bloco");
    CHECK(!e && c >= 0 && fabsf(s.meshes[s.objects[c].mesh].bmax.x - 2.0f) < 1e-5f, "cubo com size 4");
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"torus\",\"name\":\"Aro\",\"segments\":8,\"rings\":4,\"radius\":2,\"minor_radius\":0.5}", &e));
    c = mcp_t_find(&s, "Aro");
    CHECK(!e && c >= 0 && s.meshes[s.objects[c].mesh].vert_count == 32 && fabsf(s.meshes[s.objects[c].mesh].bmax.x - 2.5f) < 1e-4f,
          "torus 8 x 4, raios 2 e 0,5");
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"icosphere\",\"name\":\"Ico\",\"subdivisions\":2}", &e));
    c = mcp_t_find(&s, "Ico");
    CHECK(!e && c >= 0 && s.meshes[s.objects[c].mesh].vert_count == 162, "icosfera com 2 divisões: 162 vértices");
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"sphere\",\"name\":\"Meia\",\"segments\":12,\"rings\":6}", &e));
    c = mcp_t_find(&s, "Meia");
    CHECK(!e && c >= 0 && s.meshes[s.objects[c].mesh].vert_count == 12 * 5 + 2, "esfera 12 x 6");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"cube\",\"radius\":1}", "size");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"camera\",\"size\":1}", "size");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"cylinder\",\"segments\":2}", "segments");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"cylinder\",\"segments\":8.5}", "segments");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"cylinder\",\"segments\":\"8\"}", "segments");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"sphere\",\"radius\":0}", "radius");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"sphere\",\"segments\":100000}", "segments");
    // look_at: the object's -Z to the point, +Y up (cameras and lights)
    free(mcp_t_tool(&h, "delete_objects", "{\"names\":[\"Tubo\",\"Bloco\",\"Aro\",\"Ico\",\"Meia\"]}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Alvo\",\"location\":[1,2,0.5],\"size\":0.2}", &e));
    t = mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\",\"location\":[6,-5,4],\"look_at\":[1,2,0.5]}", &e);
    int cam = mcp_t_find(&s, "Cam");
    CHECK(!e && mcp_t_looks_at(&s, cam, v3(1, 2, 0.5f)) && mcp_t_axis(&s, cam, 1, 1.0f).z > 0.5f, "a câmera nova olha o alvo, em pé: %s", t);
    free(t);
    vec3 eye = v3(6, -5, 4), dir = cam >= 0 ? mcp_t_axis(&s, cam, 2, -1.0f) : v3(0, 0, -1);
    char ray[240];
    snprintf(ray, sizeof ray, "{\"origin\":[%g,%g,%g],\"dir\":[%.9g,%.9g,%.9g]}", eye.x, eye.y, eye.z, dir.x, dir.y, dir.z);
    t = mcp_t_tool(&h, "raycast", ray, &e);
    CHECK(!e && strstr(t, "\"Alvo\""), "o raio do centro da câmera acerta o alvo: %s", t);
    free(t);
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"light\",\"light_type\":\"AREA\",\"name\":\"Topo\",\"location\":[0,0,5],\"look_at\":[0,0,0]}", &e));
    int top = mcp_t_find(&s, "Topo");
    CHECK(!e && mcp_t_looks_at(&s, top, v3(0, 0, 0)) && fabsf(s.objects[top].rot.x) < 1e-4f && fabsf(s.objects[top].rot.z) < 1e-4f,
          "olhando reto para baixo: rotação zero");
    // transform_objects: after the location, also under a rotated parent
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"empty\",\"name\":\"Pai\",\"location\":[2,0,0],\"rotation\":[0,30,70]}", &e));
    int par = mcp_t_find(&s, "Pai");
    cam = mcp_t_find(&s, "Cam");
    top = mcp_t_find(&s, "Topo");
    if (cam >= 0 && par >= 0 && top >= 0) {
        scene_set_parent(&s, cam, par, 0, "", PARENT_SET_OBJECT);
        scene_evaluate(&s, -1);
        vec3 scale = s.objects[cam].scale;
        g_mcp_undos = 0;
        t = mcp_t_tool(&h, "transform_objects", "{\"names\":[\"Cam\",\"Topo\"],\"look_at\":[-3,1,1]}", &e);
        CHECK(!e && g_mcp_undos == 1 && mcp_t_looks_at(&s, cam, v3(-3, 1, 1)) && mcp_t_looks_at(&s, top, v3(-3, 1, 1)) &&
                  v3_len(v3_sub(s.objects[cam].scale, scale)) == 0.0f,
              "transform_objects look_at, também com pai girado: %s", t);
        free(t);
        t = mcp_t_tool(&h, "transform_objects", "{\"names\":[\"Topo\"],\"location\":[4,4,4],\"look_at\":[0,0,0]}", &e);
        CHECK(!e && mcp_t_looks_at(&s, top, v3(0, 0, 0)) && s.objects[top].loc.x == 4.0f, "location e look_at juntos: olha da posição nova: %s", t);
        free(t);
    } else CHECK(false, "os objetos do look_at");
    mcp_t_nothing(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"rotation\":[0,0,1],\"look_at\":[0,0,0]}", "look_at");
    mcp_t_nothing(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"look_at\":[1,2,0.5]}", "look_at");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"camera\",\"rotation\":[0,0,1],\"look_at\":[0,0,0]}", "look_at");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"camera\",\"location\":[1,1,1],\"look_at\":[1,1,1]}", "look_at");
    // a vector of the wrong shape: said, nothing changed (it was ignored in silence)
    printf("MCP: vetor de forma errada é recusado, não ignorado\n");
    mcp_t_nothing(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"location\":[1,2]}", "location");
    mcp_t_nothing(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"location\":[0,0,9],\"rotation\":\"90\"}", "rotation");
    mcp_t_nothing(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"location\":[1,2,3,4]}", "location");
    mcp_t_nothing(&h, "transform_objects", "{\"names\":[\"Alvo\"],\"location\":[0,0,9],\"scale\":[1,\"2\",3]}", "scale");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"cube\",\"location\":[1,2]}", "location");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"cube\",\"scale\":\"2\"}", "scale");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"light\",\"color\":[1,0]}", "color");
    mcp_t_nothing(&h, "create_object", "{\"type\":\"camera\",\"look_at\":[0,0]}", "look_at");
    mcp_t_nothing(&h, "create_material", "{\"name\":\"Ruim\",\"base_color\":[1,0]}", "base_color");
    mcp_t_nothing(&h, "create_material", "{\"name\":\"Ruim\",\"emission_color\":\"red\"}", "emission_color");
    int frame = s.frame_current;
    mcp_t_nothing(&h, "insert_keyframes", "{\"object\":\"Alvo\",\"frame\":10,\"location\":[1]}", "location");
    CHECK(s.frame_current == frame, "o quadro não mudou");
    // add_modifier: the right hint for the type this tool can't add
    printf("MCP: a dica do add_modifier\n");
    t = mcp_t_tool(&h, "add_modifier", "{\"object\":\"Alvo\",\"type\":\"WEIGHTED_NORMAL\"}", &e);
    CHECK(e && strstr(t, "setting of the mesh") && strstr(t, "weighted_normal tool") && !strstr(t, "only one"), "WEIGHTED_NORMAL: diz por quê: %s", t);
    free(t);
    free(mcp_t_tool(&h, "add_modifier", "{\"object\":\"Alvo\",\"type\":\"COLLISION\"}", &e));
    t = mcp_t_tool(&h, "add_modifier", "{\"object\":\"Alvo\",\"type\":\"COLLISION\"}", &e);
    CHECK(e && strstr(t, "already has") && strstr(t, "set_modifier"), "um só por objeto: diz o que fazer: %s", t);
    free(t);
    scene_clear(&s);
}

// S1: the scene camera, the exposure and the view transform by the Data API, and the undo that takes them back; the
// collections' parent and the objects that don't exist
static void test_mcp_s1_scene(void) {
    printf("MCP: câmera da cena, exposição, view transform e coleções (S1)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"CamB\"}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"CamA\"}", &e));
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Alvo\"}", &e));
    s.active = mcp_t_find(&s, "CamA");
    // what an undo step keeps (app.c's UndoState): taken before the change
    SceneViewState view;
    WorldRenderState world;
    scene_view_capture(&view, &s);
    world_render_capture(&world, &s.render);
    int vt0 = s.render.view_transform, look0 = s.render.look;
    float ex0 = s.render.exposure;
    g_mcp_undos = 0;
    char* t = mcp_t_tool(&h, "set_data",
                         "{\"values\":{\"scene.camera\":\"CamB\",\"scene.render.exposure\":1.5,\"scene.render.view_transform\":\"Filmic\","
                         "\"scene.render.look\":\"High Contrast\"}}",
                         &e);
    CHECK(!e && !strstr(t, "error") && strcmp(s.camera, "CamB") == 0 && render_find_camera(&s) == mcp_t_find(&s, "CamB") &&
              s.render.exposure == 1.5f && s.render.view_transform == VIEW_FILMIC && s.render.look == LOOK_HIGH && g_mcp_undos == 1,
          "set_data: câmera da cena (o render usa), exposição, view transform e look, um passo: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_data",
                   "{\"paths\":[\"scene.camera\",\"scene.render.exposure\",\"scene.render.view_transform\",\"scene.render.look\"]}", &e);
    CHECK(!e && strstr(t, "\"CamB\"") && strstr(t, "1.5") && strstr(t, "\"Filmic\"") && strstr(t, "\"High Contrast\""), "get_data lê os quatro: %s", t);
    free(t);
    scene_view_restore(&s, &view);
    world_render_restore(&s.render, &world);
    CHECK(!s.camera[0] && s.render.view_transform == vt0 && s.render.look == look0 && s.render.exposure == ex0,
          "o desfazer do app traz de volta os quatro (\"%s\" %d %d %g)", s.camera, s.render.view_transform, s.render.look, s.render.exposure);
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.exposure\":2}}", &e));
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.exposure\":0}}", &e);
    CHECK(!e && s.render.exposure == 0.0f, "a exposição volta a 0: %s", t);
    free(t);
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.camera\":\"CamB\"}}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"objects[\\\"CamB\\\"].name\":\"Principal\"}}", &e));
    CHECK(strcmp(s.camera, "Principal") == 0, "renomear a câmera leva a câmera da cena junto: \"%s\"", s.camera);
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.camera\":\"\"}}", &e);
    CHECK(!e && !s.camera[0], "\"\" tira a câmera da cena: %s", t);
    free(t);
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"scene.camera\":\"Alvo\"}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"scene.camera\":\"Nada\"}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"scene.render.exposure\":1000}}", "error");
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"scene.render.view_transform\":\"Bonito\"}}", "AgX");
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.view_transform\":\"Standard\"}}", &e));
    mcp_t_nothing(&h, "set_data", "{\"values\":{\"scene.render.look\":\"AgX - Punchy\"}}", "error");
    CHECK(!s.camera[0] && s.render.exposure == 0.0f && s.render.view_transform == VIEW_STANDARD, "as recusas não mudaram nada");
    t = mcp_t_tool(&h, "search_api", "{\"query\":\"view transform\",\"kind\":\"property\"}", &e);
    CHECK(!e && strstr(t, "view_transform"), "search_api acha o caminho: %s", t);
    free(t);
    // move_to_collection
    mcp_t_nothing(&h, "move_to_collection", "{\"objects\":[\"Alvo\",\"Fantasma\"],\"collection\":\"Carro\"}", "Fantasma");
    mcp_t_nothing(&h, "move_to_collection", "{\"objects\":[\"Alvo\",7],\"collection\":\"Carro\"}", "objects");
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "move_to_collection", "{\"objects\":[\"Alvo\"],\"collection\":\"Rodas\",\"parent\":\"Carro\"}", &e);
    int car = scene_coll_find(&s, "Carro"), wheels = scene_coll_find(&s, "Rodas"), cube = mcp_t_find(&s, "Alvo");
    CHECK(!e && car > 0 && wheels > 0 && scene_coll_is_ancestor(&s, car, wheels) && scene_coll_depth(&s, wheels) == 2 &&
              scene_coll_has(&s, wheels, cube) && g_mcp_undos == 1,
          "coleção dentro de outra (o pai é criado), um passo: %s", t);
    free(t);
    t = mcp_t_tool(&h, "move_to_collection", "{\"objects\":[\"Alvo\"],\"collection\":\"Rodas\",\"parent\":\"Scene Collection\"}", &e);
    wheels = scene_coll_find(&s, "Rodas");
    CHECK(!e && wheels > 0 && scene_coll_depth(&s, wheels) == 1, "volta para a raiz: %s", t);
    free(t);
    free(mcp_t_tool(&h, "move_to_collection", "{\"objects\":[\"Alvo\"],\"collection\":\"Rodas\",\"parent\":\"Carro\"}", &e));
    mcp_t_nothing(&h, "move_to_collection", "{\"objects\":[\"Alvo\"],\"collection\":\"Carro\",\"parent\":\"Rodas\"}", "parent");
    mcp_t_nothing(&h, "move_to_collection", "{\"objects\":[\"Alvo\"],\"collection\":\"Nova\",\"parent\":\"Nova\"}", "parent");
    scene_clear(&s);
}

// get_material's text from "nodes" to the end: the nodes' list and the links' list as JSON (malloc'd), to send back.
static bool mcp_t_graph(const char* text, char** nodes, char** links) {
    const char* n = strstr(text, "\"nodes\":");
    const char* l = n ? strstr(n, ",\"links\":") : NULL;
    size_t len = strlen(text);
    if (!n || !l || len < 2) return false;
    n += 8;
    size_t nl = (size_t)(l - n), ll = len - 1 - (size_t)(l + 9 - text); // the last char closes the object
    *nodes = calloc(1, nl + 1);
    *links = calloc(1, ll + 1);
    if (!*nodes || !*links) return false;
    memcpy(*nodes, n, nl);
    memcpy(*links, l + 9, ll);
    return true;
}

// S2: every node of get_material has a name of its own, edit_material reaches each one, and what get_material says
// edit_material takes back
static void test_mcp_s2_nodes(void) {
    printf("MCP: nomes únicos dos nodes, x/y e a ida e volta get_material -> edit_material (S2)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    bool e = false;
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Rotulo\"}", &e));
    int mi = s.material_count - 1;
    NodeTree* t = s.materials[mi].tree;
    char* r = mcp_t_tool(&h, "edit_material",
                         "{\"material\":\"Rotulo\",\"add_nodes\":[{\"type\":\"ShaderNodeTexImage\",\"x\":-640,\"y\":120},"
                         "{\"type\":\"ShaderNodeTexImage\",\"x\":-640,\"y\":-180}]}",
                         &e);
    int first = t->node_count - 2, second = t->node_count - 1;
    CHECK(!e && strstr(r, "\"Image Texture\"") && strstr(r, "\"Image Texture.001\""), "edit_material diz os nomes dos nodes novos: %s", r);
    free(r);
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"Rotulo\"}", &e);
    CHECK(!e && strstr(r, "\"name\":\"Image Texture\",") && strstr(r, "\"name\":\"Image Texture.001\",") && strstr(r, "\"x\":-640,\"y\":-180"),
          "dois Image Texture sem nome: nomes diferentes, com x e y: %s", r);
    free(r);
    r = mcp_t_tool(&h, "edit_material",
                   "{\"material\":\"Rotulo\",\"props\":{\"Image Texture.001.Extension\":\"Clip\"},"
                   "\"links\":[[\"Image Texture.001.Color\",\"Principled BSDF.Base Color\"]]}",
                   &e);
    const NodeDef* pd = node_def(t->nodes[nodetree_surface_principled(t)].type);
    int base = -1;
    for (int k = 0; pd && k < pd->nin; k++)
        if (!strcmp(pd->in[k].name, "Base Color")) base = k;
    int link = nodetree_input_link(t, nodetree_surface_principled(t), base);
    CHECK(!e && link >= 0 && t->links[link].from == second, "edit_material acerta o segundo: %s", r);
    free(r);
    // duplicates made in the interface (no label at all)
    int a = nodetree_add_node(t, NODE_TEX_NOISE, -900, 0), b = nodetree_add_node(t, NODE_TEX_NOISE, -900, -300);
    CHECK(a >= 0 && b >= 0, "dois Noise feitos fora do MCP");
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"Rotulo\"}", &e);
    CHECK(!e && strstr(r, "\"name\":\"Noise Texture\",") && strstr(r, "\"name\":\"Noise Texture.001\","), "também ganham nomes diferentes: %s", r);
    free(r);
    free(mcp_t_tool(&h, "edit_material", "{\"material\":\"Rotulo\",\"inputs\":{\"Noise Texture.001.Scale\":11}}", &e));
    const NodeDef* nd = node_def(NODE_TEX_NOISE);
    int scale = -1;
    for (int k = 0; nd && k < nd->nin; k++)
        if (!strcmp(nd->in[k].name, "Scale")) scale = k;
    CHECK(!e && scale >= 0 && b >= 0 && t->nodes[b].in[scale][0] == 11.0f && t->nodes[a].in[scale][0] != 11.0f, "a entrada vai para o segundo Noise");
    // removing the first keeps the second's name
    free(mcp_t_tool(&h, "edit_material", "{\"material\":\"Rotulo\",\"remove_nodes\":[\"Noise Texture\"]}", &e));
    r = mcp_t_tool(&h, "get_material", "{\"name\":\"Rotulo\"}", &e);
    CHECK(strstr(r, "\"name\":\"Noise Texture.001\",") && !strstr(r, "\"name\":\"Noise Texture\","), "tirar o primeiro não renomeia o segundo: %s", r);
    free(r);
    int count = t->node_count;
    nodetree_add_node(t, NODE_TEX_VORONOI, -900, 300);
    nodetree_add_node(t, NODE_TEX_VORONOI, -900, 600);
    r = mcp_t_tool(&h, "edit_material", "{\"material\":\"Rotulo\",\"remove_nodes\":[\"Voronoi Texture\",\"Voronoi Texture.001\"]}", &e);
    CHECK(!e && t->node_count == count && !strstr(r, "no node"), "os dois repetidos saem numa chamada: %s", r);
    free(r);
    // an asked name that is taken gets a number, and the answer says it
    r = mcp_t_tool(&h, "edit_material",
                   "{\"material\":\"Rotulo\",\"add_nodes\":[{\"type\":\"ShaderNodeMath\",\"name\":\"Conta\"},{\"type\":\"ShaderNodeMath\",\"name\":\"Conta\"}]}", &e);
    CHECK(!e && strstr(r, "\"Conta.001\""), "nome repetido pedido: vira Conta.001: %s", r);
    free(r);
    // two sockets of the same name (Math's Value, Mix Shader's Shader): each one is reached and told apart
    r = mcp_t_tool(&h, "edit_material",
                   "{\"material\":\"Rotulo\",\"add_nodes\":[{\"type\":\"ShaderNodeValue\",\"name\":\"Valor\"},{\"type\":\"ShaderNodeBsdfDiffuse\",\"name\":\"Fosco\"},"
                   "{\"type\":\"ShaderNodeMixShader\",\"name\":\"Mistura\"}],\"inputs\":{\"Conta.1\":7},"
                   "\"links\":[[\"Valor.Value\",\"Conta.001.1\"],[\"Fosco.BSDF\",\"Mistura.2\"]]}",
                   &e);
    CHECK(!e && !strstr(r, "failed"), "entradas repetidas pelo número: %s", r);
    free(r);
    char* got = mcp_t_tool(&h, "get_material", "{\"name\":\"Rotulo\"}", &e);
    // the round trip: a second material rebuilt only from what get_material said
    free(mcp_t_tool(&h, "create_material", "{\"name\":\"Copia\"}", &e));
    char *nodes = NULL, *links = NULL;
    bool cut = mcp_t_graph(got, &nodes, &links);
    size_t cap = cut ? strlen(nodes) + strlen(links) + 200 : 0;
    char* args = cut ? malloc(cap) : NULL;
    if (args) {
        free(mcp_t_tool(&h, "edit_material", "{\"material\":\"Copia\",\"remove_nodes\":[\"Principled BSDF\",\"Material Output\"]}", &e));
        snprintf(args, cap, "{\"material\":\"Copia\",\"add_nodes\":%s,\"links\":%s}", nodes, links);
        r = mcp_t_tool_big(&h, "edit_material", args, &e);
        CHECK(!e && !strstr(r, "failed"), "edit_material aceita o que get_material disse: %s", r);
        free(r);
        char* again = mcp_t_tool(&h, "get_material", "{\"name\":\"Copia\"}", &e);
        const char *g1 = strstr(got, "\"nodes\":"), *g2 = strstr(again, "\"nodes\":");
        CHECK(g1 && g2 && strcmp(g1, g2) == 0, "o grafo refeito é igual:\n    %s\n    %s", g1 ? g1 : "-", g2 ? g2 : "-");
        free(again);
    } else CHECK(false, "get_material tem nodes e links: %s", got);
    CHECK(strstr(got, "\"links\":[[\""), "os links vêm em pares, como o edit_material recebe: %s", got);
    free(args);
    free(nodes);
    free(links);
    free(got);
    scene_clear(&s);
}

static void test_mcp_tools(void) {
    printf("MCP: as ferramentas numa cena\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_READ);
    bool e = false;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"cube\"}", &e);
    CHECK(e && strstr(t, "read only") && s.object_count == 0, "só ler: criar é recusado e a cena não muda");
    free(t);
    h.access = MCP_ACCESS_EDIT;
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "create_object", "{\"type\":\"sphere\",\"name\":\"Bola\",\"location\":[1,2,3],\"rotation\":[0,0,90],\"scale\":2,\"collection\":\"Props\"}", &e);
    int ball = s.object_count == 1 ? 0 : -1;
    CHECK(!e && ball == 0 && strcmp(s.objects[0].name, "Bola") == 0 && s.objects[0].loc.z == 3.0f && fabsf(s.objects[0].rot.z - TL_PI / 2) < 1e-4f &&
              s.objects[0].scale.y == 2.0f && scene_coll_find(&s, "Props") > 0 && g_mcp_undos == 1,
          "create_object: nome, posição, graus, escala, coleção nova e um passo de desfazer: %s", t);
    free(t);
    { // tlender.log: the tool and its duration, never the arguments ("Bola", "Props")
        static char dump[CRASH_LOG_LINES * (CRASH_LOG_LINE_LEN + 32)];
        tl_log_dump(dump, sizeof dump, 4);
        const char* ln = strstr(dump, "MCP: create_object ok em ");
        CHECK(ln && strstr(ln, " ms") && !strstr(dump, "Bola") && !strstr(dump, "Props"),
              "a chamada MCP no log com a ferramenta e a duração, sem os argumentos");
    }
    t = mcp_t_tool(&h, "create_object", "{\"type\":\"light\",\"light_type\":\"SUN\",\"name\":\"Sol\",\"energy\":3}", &e);
    int sun = s.object_count - 1;
    CHECK(!e && s.objects[sun].type == OBJ_LIGHT && s.objects[sun].light_type == LIGHT_SUN && s.objects[sun].light_power_w == 3.0f,
          "create_object: luz do sol com força");
    free(t);
    t = mcp_t_tool(&h, "create_object", "{\"type\":\"dragao\"}", &e);
    CHECK(e && g_mcp_undos == 2, "tipo errado: erro, sem passo de desfazer");
    free(t);
    t = mcp_t_tool(&h, "list_objects", "{\"type\":\"MESH\"}", &e);
    CHECK(!e && strstr(t, "\"Bola\"") && !strstr(t, "\"Sol\"") && strstr(t, "\"total\":1") && strstr(t, "\"collection\":\"Props\""),
          "list_objects filtra pelo tipo: %s", t);
    free(t);
    t = mcp_t_tool(&h, "scene_overview", NULL, &e);
    CHECK(!e && strstr(t, "\"Bola:MESH\"") && strstr(t, "\"Props\""), "scene_overview: %.200s", t);
    free(t);
    // materials
    t = mcp_t_tool(&h, "create_material", "{\"name\":\"Tinta\",\"base_color\":[0.8,0.1,0.05],\"metallic\":1,\"roughness\":0.2,\"assign_to\":[\"Bola\"]}", &e);
    int mat = s.material_count - 1;
    float col[3] = { 0 };
    if (mat >= 0) material_viewport_color(&s.materials[mat], col);
    CHECK(!e && mat >= 0 && s.objects[ball].slot_count == 1 && s.objects[ball].mat_slots[0] == mat && fabsf(col[0] - 0.8f) < 1e-4f &&
              fabsf(col[1] - 0.1f) < 1e-4f,
          "create_material: cor base, atribuído: %s", t);
    free(t);
    t = mcp_t_tool(&h, "edit_material",
                   "{\"material\":\"Tinta\",\"add_nodes\":[{\"type\":\"ShaderNodeTexNoise\",\"name\":\"Ruido\",\"inputs\":{\"Scale\":8}}],"
                   "\"links\":[[\"Ruido.Color\",\"Principled BSDF.Base Color\"]],\"inputs\":{\"Principled BSDF.Roughness\":0.9}}", &e);
    NodeTree* tree = mat >= 0 ? s.materials[mat].tree : NULL;
    int noise = -1, pbsdf = tree ? nodetree_surface_principled(tree) : -1;
    for (int i = 0; tree && i < tree->node_count; i++)
        if (strcmp(tree->nodes[i].label, "Ruido") == 0) noise = i;
    const NodeDef* pd = pbsdf >= 0 ? node_def(tree->nodes[pbsdf].type) : NULL;
    int base = -1, rough = -1;
    for (int k = 0; pd && k < pd->nin; k++) {
        if (!strcmp(pd->in[k].name, "Base Color")) base = k;
        if (!strcmp(pd->in[k].name, "Roughness")) rough = k;
    }
    int link = pbsdf >= 0 && base >= 0 ? nodetree_input_link(tree, pbsdf, base) : -1;
    CHECK(!e && noise >= 0 && link >= 0 && tree->links[link].from == noise && rough >= 0 && fabsf(tree->nodes[pbsdf].in[rough][0] - 0.9f) < 1e-5f,
          "edit_material: node novo com nome, ligação e entrada: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_material", "{\"name\":\"Tinta\"}", &e);
    CHECK(!e && strstr(t, "[\"Ruido.Color\",\"Principled BSDF.Base Color\"]") && strstr(t, "\"Scale\":8") && strstr(t, "\"Bola\""),
          "get_material: nodes, entradas mudadas, ligações e quem usa: %.300s", t);
    free(t);
    t = mcp_t_tool(&h, "edit_material", "{\"material\":\"Tinta\",\"links\":[[\"Nada.Color\",\"Principled BSDF.Base Color\"]]}", &e);
    CHECK(e && strstr(t, "Nada.Color"), "ligação para um node que não existe: erro claro");
    free(t);
    // modifiers
    t = mcp_t_tool(&h, "add_modifier", "{\"object\":\"Bola\",\"type\":\"SUBSURF\",\"settings\":{\"levels\":2}}", &e);
    int mods[8];
    int nm = mods_of_object(&s, ball, mods, 8);
    char params[4096] = "";
    if (nm > 0) modifier_params(&s.mods.items[mods[0]], params, sizeof params);
    CHECK(!e && nm == 1 && strstr(params, "levels=2"), "add_modifier com configuração: %s", t);
    free(t);
    t = mcp_t_tool(&h, "set_modifier", "{\"object\":\"Bola\",\"modifier\":\"SUBSURF\",\"settings\":{\"levels\":3},\"render\":false}", &e);
    if (nm > 0) modifier_params(&s.mods.items[mods[0]], params, sizeof params);
    CHECK(!e && strstr(params, "levels=3") && !(s.mods.items[mods[0]].flags & MODF_RENDER), "set_modifier: configuração e render");
    free(t);
    t = mcp_t_tool(&h, "get_object", "{\"name\":\"Bola\"}", &e);
    CHECK(!e && strstr(t, "\"modifiers\"") && strstr(t, "\"type\":\"SUBSURF\"") && strstr(t, "\"material_slots\":[\"Tinta\"]") &&
              strstr(t, "\"bounds_min\""),
          "get_object: modificadores, materiais, limites: %.200s", t);
    free(t);
    t = mcp_t_tool(&h, "add_modifier", "{\"object\":\"Bola\",\"type\":\"VOAR\"}", &e);
    CHECK(e && strstr(t, "search_api"), "modificador desconhecido aponta a busca");
    free(t);
    // keys
    s.frame_start = 1, s.frame_end = 48;
    t = mcp_t_tool(&h, "insert_keyframes", "{\"object\":\"Bola\",\"frame\":1,\"location\":[0,0,0]}", &e);
    free(t);
    t = mcp_t_tool(&h, "insert_keyframes", "{\"object\":\"Bola\",\"frame\":25,\"location\":[5,0,0]}", &e);
    free(t);
    anim_evaluate_scene(&s, 13);
    CHECK(!e && s.objects[ball].loc.x > 1.0f && s.objects[ball].loc.x < 4.0f, "insert_keyframes: no meio do caminho x = %g", s.objects[ball].loc.x);
    t = mcp_t_tool(&h, "get_animation", "{\"object\":\"Bola\"}", &e);
    CHECK(!e && strstr(t, "\"location[0]\"") && strstr(t, "[25,5"), "get_animation: %.200s", t);
    free(t);
    // Data API
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"objects[\\\"Sol\\\"].data.energy\":7,\"scene.frame_end\":96,\"objects[\\\"Nada\\\"].location\":[1,1,1]}}", &e);
    CHECK(!e && s.objects[sun].light_power_w == 7.0f && s.frame_end == 96 && strstr(t, "error"), "set_data: luz, cena, e o erro do caminho errado: %s", t);
    free(t);
    t = mcp_t_tool(&h, "get_data", "{\"paths\":[\"scene.frame_end\",\"objects[\\\"Sol\\\"].data.light_type\"]}", &e);
    CHECK(!e && strstr(t, "96") && strstr(t, "\"SUN\""), "get_data: %s", t);
    free(t);
    // operators
    scene_select_only(&s, ball);
    float x0 = s.objects[ball].loc.x;
    g_mcp_undos = 0;
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"object.translate\",\"args\":{\"x\":2}}", &e);
    CHECK(!e && fabsf(s.objects[ball].loc.x - x0 - 2.0f) < 1e-5f && g_mcp_undos == 1, "run_operator com argumentos, um passo: %s", t);
    free(t);
    t = mcp_t_tool(&h, "run_operator", "{\"lines\":[\"object.select_all action=deselect\",\"object.voar\",\"object.select_all\"]}", &e);
    CHECK(e && strstr(t, "unknown operator") && !strstr(t, "\"op\":\"object.select_all\",\"result\":\"done\",\"answer\":\"2\""),
          "linhas: para no primeiro erro: %s", t);
    free(t);
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"GROUP\"}", &e);
    CHECK(e && strstr(t, "refused"), "ação do keymap sem janela: recusada");
    free(t);
    t = mcp_t_tool(&h, "transform_objects", "{\"names\":[\"Bola\",\"Sol\"],\"location\":[0,0,1],\"relative\":true}", &e);
    CHECK(!e && strstr(t, "2 transformed"), "transform_objects relativo");
    free(t);
    // reference and math
    t = mcp_t_tool(&h, "search_api", "{\"query\":\"bevel\"}", &e);
    CHECK(!e && strstr(t, "BEVEL"), "search_api: %.160s", t);
    free(t);
    t = mcp_t_tool(&h, "get_api", "{\"id\":[\"object.add\",\"nada.disso\"]}", &e);
    CHECK(!e && strstr(t, "type=cube") && strstr(t, "not found"), "get_api de dois ids");
    free(t);
    t = mcp_t_tool(&h, "evaluate", "{\"expression\":\"1m + 30cm\",\"unit\":\"length\"}", &e);
    CHECK(!e && strcmp(t, "1.3") == 0, "evaluate com unidades: %s", t);
    free(t);
    t = mcp_t_tool(&h, "evaluate", "{\"expression\":\"__import__('os')\"}", &e);
    CHECK(e, "evaluate não roda código");
    free(t);
    t = mcp_t_tool(&h, "capture_viewport", NULL, &e);
    CHECK(e && strstr(t, "window"), "sem janela: a captura diz por quê");
    free(t);
    // a render, small: an image comes back
    {
        char body[512];
        snprintf(body, sizeof body, "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"tools/call\",\"params\":{\"name\":\"render_image\",\"arguments\":"
                                    "{\"samples\":1,\"percent\":5,\"max_size\":64}}}");
        char* r = mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"location\":[0,-8,2],\"rotation\":[80,0,0]}", &e);
        free(r);
        int st = 0;
        char* out = mcp_t_call(&h, body, &st);
        CHECK(st == 200 && out && strstr(out, "\"type\":\"image\"") && strstr(out, "image/png") && strstr(out, "iVBOR"),
              "render_image devolve um PNG (%.120s)", out ? out : "");
        free(out);
    }
    t = mcp_t_tool(&h, "delete_objects", "{\"names\":[\"Sol\"]}", &e);
    CHECK(!e && mcp_t_find(&s, "Sol") < 0, "delete_objects");
    free(t);
    t = mcp_t_tool(&h, "run_python", "{\"code\":\"print(1)\"}", &e);
    CHECK(e && strstr(t, "Python is off"), "run_python desligado por padrão");
    free(t);
    scene_clear(&s);
}

// --- A real round trip: the server thread, the main thread answering, an HTTP client ---------------------------------

typedef struct McpClientJob {
    int port;
    int status[4];
    char session[80];
    char* bodies[4];
} McpClientJob;

static int mcp_t_client(void* arg) {
    McpClientJob* j = arg;
    const char* init = "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2025-11-25\",\"clientInfo\":{\"name\":\"http\"}}}";
    McpHttpAnswer a;
    const char* auth = "Content-Type: application/json\r\nAccept: application/json, text/event-stream\r\nAuthorization: Bearer segredo-de-teste\r\n";
    if (mcp_http_post("127.0.0.1", j->port, "POST", "/mcp", auth, init, strlen(init), &a, 10000)) {
        j->status[0] = a.status;
        j->bodies[0] = a.body;
        snprintf(j->session, sizeof j->session, "%s", a.session);
    }
    char h2[512];
    snprintf(h2, sizeof h2, "%sMcp-Session-Id: %s\r\n", auth, j->session);
    const char* call = "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"tools/call\",\"params\":{\"name\":\"create_object\",\"arguments\":{\"type\":\"cube\",\"name\":\"PelaRede\"}}}";
    if (mcp_http_post("127.0.0.1", j->port, "POST", "/mcp", h2, call, strlen(call), &a, 10000)) j->status[1] = a.status, j->bodies[1] = a.body;
    const char* bad = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"ping\"}";
    if (mcp_http_post("127.0.0.1", j->port, "POST", "/mcp", "Authorization: Bearer x\r\n", bad, strlen(bad), &a, 10000))
        j->status[2] = a.status, j->bodies[2] = a.body;
    if (mcp_http_post("127.0.0.1", j->port, "DELETE", "/mcp", h2, NULL, 0, &a, 10000)) j->status[3] = a.status, j->bodies[3] = a.body;
    return 0;
}

static void test_mcp_network(void) {
    printf("MCP: pela rede de verdade (127.0.0.1)\n");
    static Scene s;
    scene_init_empty(&s);
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    char err[200] = "";
    bool up = mcp_net_start(0, false, err, sizeof err);
    CHECK(up && mcp_net_port() > 0, "o servidor escuta em 127.0.0.1:%d %s", mcp_net_port(), err);
    if (!up) return;
    McpClientJob job;
    memset(&job, 0, sizeof job);
    job.port = mcp_net_port();
    TlThread* th = tl_thread_start(mcp_t_client, &job);
    double t0 = tl_time_seconds();
    while (job.status[3] == 0 && tl_time_seconds() - t0 < 20.0) { // the main thread's loop
        mcp_serve_tick(&h);
        tl_sleep_seconds(0.001);
    }
    tl_thread_join(th);
    CHECK(job.status[0] == 200 && job.session[0] && job.bodies[0] && strstr(job.bodies[0], "\"serverInfo\""), "initialize pela rede, sessão %s",
          job.session);
    CHECK(job.status[1] == 200 && mcp_t_find(&s, "PelaRede") >= 0, "tools/call pela rede criou o objeto");
    CHECK(job.status[2] == 401, "token errado pela rede: 401");
    CHECK(job.status[3] == 200, "DELETE encerra a sessão");
    for (int i = 0; i < 4; i++) free(job.bodies[i]);
    // nobody answers on the main thread: 503 after the wait, nothing hangs
    mcp_net_set_timeouts(0.3, 1.0);
    McpHttpAnswer a;
    const char* ping = "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"ping\"}";
    bool got = mcp_http_post("127.0.0.1", mcp_net_port(), "POST", "/mcp", "Authorization: Bearer segredo-de-teste\r\n", ping, strlen(ping), &a, 5000);
    CHECK(got && a.status == 503, "a janela ocupada: 503 depois da espera (%d)", got ? a.status : -1);
    if (got) free(a.body);
    mcp_net_set_timeouts(20.0, 900.0);
    int port = mcp_net_port();
    mcp_net_stop();
    CHECK(!mcp_net_running() && !mcp_http_post("127.0.0.1", port, "POST", "/mcp", NULL, ping, strlen(ping), &a, 1000), "desligado: ninguém escuta");
    scene_clear(&s);
}

// F3-1 / F3-2: outside Object Mode, and the interpolation names
static bool mcp_t_mode_edits(void* app, char* why, size_t cap) {
    (void)app;
    snprintf(why, cap, "Tlender is not in Object Mode");
    return false;
}
static bool g_mcp_only_mode;
static bool mcp_t_only_mode(void* app) {
    (void)app;
    return g_mcp_only_mode;
}
static int g_mcp_keys[8], g_mcp_key_count;
static bool mcp_t_run_action(void* app, int action) {
    (void)app;
    if (g_mcp_key_count < 8) g_mcp_keys[g_mcp_key_count++] = action;
    return true;
}
static Scene* g_mcp_scene;
static void mcp_t_op_context(void* app, struct OpContext* c) {
    (void)app;
    memset(c, 0, sizeof *c);
    c->scene = g_mcp_scene;
    c->run_action = mcp_t_run_action;
}

static void test_mcp_f3(void) {
    printf("MCP: fora do Modo Objeto e nomes da interpolação (F3)\n");
    static Scene s;
    scene_init_empty(&s);
    g_mcp_scene = &s;
    McpHost h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    h.op_context = mcp_t_op_context;
    h.python = true;
    bool e = false;
    char* t = mcp_t_tool(&h, "create_object", "{\"type\":\"cube\",\"name\":\"Caixa\"}", &e);
    free(t);
    h.edits_ok = mcp_t_mode_edits;
    h.only_mode_blocks = mcp_t_only_mode;
    g_mcp_only_mode = true;
    g_mcp_key_count = 0;
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"TOGGLE_EDIT\"}", &e);
    CHECK(!e && g_mcp_key_count == 1 && g_mcp_keys[0] == KM_TOGGLE_EDIT && strstr(t, "queued"), "no Modo Edição, TOGGLE_EDIT roda: %s", t);
    free(t);
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"data.get\",\"args\":{\"path\":\"scene.fps\"}}", &e);
    CHECK(!e && strstr(t, "answer"), "no Modo Edição, data.get responde: %s", t);
    free(t);
    t = mcp_t_tool(&h, "run_operator", "{\"lines\":[\"  object.add type=cube\"]}", &e);
    CHECK(e && s.object_count == 1 && strstr(t, "Object Mode"), "no Modo Edição, operador de dados continua recusado: %s", t);
    free(t);
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"paint.weight_set\"}", &e);
    CHECK(e && strstr(t, "Object Mode"), "no Modo Edição, os pesos (sem checagem de modo própria) também: %s", t);
    free(t);
    t = mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.frame_end\":5}}", &e);
    bool kept = e && s.frame_end != 5;
    free(t);
    t = mcp_t_tool(&h, "run_python", "{\"code\":\"print(1)\"}", &e);
    CHECK(kept && e && strstr(t, "Object Mode"), "no Modo Edição, set_data e run_python continuam recusados");
    free(t);
    g_mcp_only_mode = false;
    g_mcp_key_count = 0;
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"TOGGLE_EDIT\"}", &e);
    CHECK(e && g_mcp_key_count == 0, "com um arraste ou playblast rodando, nem as teclas");
    free(t);
    g_mcp_only_mode = true;
    h.access = MCP_ACCESS_READ;
    t = mcp_t_tool(&h, "run_operator", "{\"operator\":\"TOGGLE_EDIT\"}", &e);
    CHECK(e && g_mcp_key_count == 0 && strstr(t, "read only"), "só leitura continua sem run_operator: %s", t);
    free(t);
    h.access = MCP_ACCESS_EDIT;
    h.edits_ok = NULL;
    // interpolation names
    t = mcp_t_tool(&h, "insert_keyframes", "{\"object\":\"Caixa\",\"frame\":1,\"location\":[0,0,0]}", &e);
    free(t);
    t = mcp_t_tool(&h, "insert_keyframes", "{\"object\":\"Caixa\",\"frame\":11,\"location\":[10,0,0]}", &e);
    free(t);
    t = mcp_t_tool(&h, "get_animation", "{\"object\":\"Caixa\"}", &e);
    CHECK(!e && !strstr(t, "CONSTANT") && !strstr(t, "LINEAR"), "key Bezier não sai como outra interpolação: %s", t);
    free(t);
    for (int i = 0; i < s.action_cap; i++)
        for (int k = 0; s.actions[i].used && k < s.actions[i].curve_count; k++)
            s.actions[i].curves[k].keys[0].interp = INTERP_CONSTANT;
    t = mcp_t_tool(&h, "get_animation", "{\"object\":\"Caixa\"}", &e);
    CHECK(!e && strstr(t, "\"CONSTANT\"") && !strstr(t, "BEZIER"), "key Constant sai como CONSTANT: %s", t);
    free(t);
    scene_clear(&s);
}

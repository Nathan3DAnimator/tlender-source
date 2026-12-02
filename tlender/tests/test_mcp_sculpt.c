// MCP tests of the sculpt tools (tlender_tests mcp-sculpt). Included by test_core.c after test_mcp.c, test_mcp_mesh.c
// (mcp_t_json, mcp_t_surface_args, mcp_t_state) and test_mcp_view.c (mcp_t_has, mcp_t_view, mcp_t_cover,
// mcp_t_view_refused).
#include "mcp_sculpt.h"
#include "mesh_attr.h"
#include "mesh_undo.h"
#include "shapekey.h"

// A sphere of radius 1 made of a subdivided cube (n x n quads per side, 6 n^2 + 2 shared vertices, outward faces).
static char* mcp_t_sphere_args(const char* name, int n) {
    int side = n + 1;
    int* id = malloc(sizeof *id * (size_t)side * side * side);
    size_t verts = 6u * (size_t)n * n + 2, cap = verts * 90 + 256, len = 0;
    char* a = malloc(cap);
    if (!id || !a) {
        free(id), free(a);
        return NULL;
    }
    len += (size_t)snprintf(a + len, cap - len, "{\"name\":\"%s\",\"verts\":[", name);
    int count = 0;
    for (int z = 0; z <= n; z++)
        for (int y = 0; y <= n; y++)
            for (int x = 0; x <= n; x++) {
                id[(z * side + y) * side + x] = -1;
                if (x && x < n && y && y < n && z && z < n) continue;
                // equal angles per quad (tan): an even tessellation
                vec3 p = v3_norm(v3(tanf(((float)x / n - 0.5f) * TL_PI * 0.5f), tanf(((float)y / n - 0.5f) * TL_PI * 0.5f),
                                    tanf(((float)z / n - 0.5f) * TL_PI * 0.5f)));
                len += (size_t)snprintf(a + len, cap - len, "%s%.7g,%.7g,%.7g", count ? "," : "", p.x, p.y, p.z);
                id[(z * side + y) * side + x] = count++;
            }
    len += (size_t)snprintf(a + len, cap - len, "],\"faces\":[");
    bool first = true;
    for (int axis = 0; axis < 3; axis++)
        for (int high = 0; high < 2; high++)
            for (int j = 0; j < n; j++)
                for (int i = 0; i < n; i++) {
                    int q[4];
                    for (int k = 0; k < 4; k++) {
                        int c[3];
                        c[axis] = high ? n : 0;
                        c[(axis + 1) % 3] = i + (k == 1 || k == 2);
                        c[(axis + 2) % 3] = j + (k >= 2);
                        q[k] = id[(c[2] * side + c[1]) * side + c[0]];
                    }
                    len += (size_t)snprintf(a + len, cap - len, "%s[%d,%d,%d,%d]", first ? "" : ",", q[0], q[high ? 1 : 3], q[2], q[high ? 3 : 1]);
                    first = false;
                }
    snprintf(a + len, cap - len, "]}");
    free(id);
    return a;
}

static vec3 mcp_t_sculpt_flat(uint32_t i, uint32_t k, uint32_t nu, uint32_t nv) {
    return v3((float)i / (float)nu * 2.0f - 1.0f, (float)k / (float)nv * 2.0f - 1.0f, 0.0f);
}

// The mesh of a new object "Alvo": a sphere (n quads per cube side) or a flat grid of 2 x 2 m (n x n quads).
static Mesh* mcp_t_sculpt_scene(Scene* s, McpHost* h, bool sphere, int n) {
    scene_init_empty(s);
    *h = mcp_t_host(s, MCP_ACCESS_EDIT);
    char* args = sphere ? mcp_t_sphere_args("Alvo", n)
                        : mcp_t_surface_args("\"name\":\"Alvo\",", (uint32_t)n, (uint32_t)n, false, mcp_t_sculpt_flat);
    bool e = true;
    char* t = args ? mcp_t_tool_big(h, "create_mesh", args, &e) : NULL;
    CHECK(!e, "a malha do teste: %.300s", t ? t : "sem memória");
    free(t);
    free(args);
    int obj = mcp_t_find(s, "Alvo");
    g_mcp_undos = 0;
    return !e && obj >= 0 ? &s->meshes[s->objects[obj].mesh] : NULL;
}

static vec3* mcp_t_positions(const Mesh* m) {
    vec3* p = malloc(sizeof *p * (m->vert_count ? m->vert_count : 1));
    if (p) memcpy(p, m->co, sizeof *p * m->vert_count);
    return p;
}

static uint32_t mcp_t_nearest(const vec3* co, uint32_t n, vec3 p) {
    uint32_t best = 0;
    float bd = 1e30f;
    for (uint32_t v = 0; v < n; v++) {
        float d = v3_len(v3_sub(co[v], p));
        if (d < bd) bd = d, best = v;
    }
    return best;
}

// The distance of p to the polyline.
static float mcp_t_path_dist(vec3 p, const vec3* path, int n) {
    float best = 1e30f;
    for (int i = 0; i < n; i++) {
        vec3 a = path[i], d = v3_sub(path[i + 1 < n ? i + 1 : i], a);
        float l = v3_dot(d, d), t = l > 0 ? clampf(v3_dot(v3_sub(p, a), d) / l, 0, 1) : 0;
        float x = v3_len(v3_sub(p, v3_add(a, v3_scale(d, t))));
        if (x < best) best = x;
    }
    return best;
}

// How many vertices moved, and how many of them are farther than reach from the path (measured where they were).
static uint32_t mcp_t_moved(const Mesh* m, const vec3* before, const vec3* path, int n, float reach, uint32_t* outside) {
    uint32_t moved = 0;
    *outside = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        if (v3_len(v3_sub(m->co[v], before[v])) <= 1e-7f) continue;
        moved++;
        if (path && mcp_t_path_dist(before[v], path, n) > reach) (*outside)++;
    }
    return moved;
}

static uint64_t mcp_t_topology(const Mesh* m) {
    uint64_t h = 1469598103934665603ull;
    for (uint32_t i = 0; i < m->loop_count; i++) h = (h ^ m->loops[i]) * 1099511628211ull;
    for (uint32_t f = 0; f < m->face_count; f++) h = (h ^ m->face_size[f]) * 1099511628211ull;
    return h ^ m->vert_count;
}

// "[x,y,z, ...]"
static const char* mcp_t_flat_list(const vec3* p, int n, char* out, size_t cap) {
    size_t len = (size_t)snprintf(out, cap, "[");
    for (int i = 0; i < n && len < cap; i++)
        len += (size_t)snprintf(out + len, cap - len, "%s%.7g,%.7g,%.7g", i ? "," : "", p[i].x, p[i].y, p[i].z);
    if (len < cap) snprintf(out + len, cap - len, "]");
    return out;
}

static double mcp_t_answer_num(const char* text, const char* key) {
    JsonDoc d;
    if (!mcp_t_json(text, &d)) return -12345.0;
    double v = json_get_num(&d.root, key, -12345.0);
    json_free(&d);
    return v;
}

static double mcp_t_volume(McpHost* h, const char* object) {
    char args[160];
    snprintf(args, sizeof args, "{\"object\":\"%s\"}", object);
    bool e = false;
    char* t = mcp_t_tool(h, "measure", args, &e);
    double v = e ? -1.0 : mcp_t_answer_num(t, "volume");
    free(t);
    return v;
}

// A stroke of `brush` over `path`; the answer (the caller frees it).
static char* mcp_t_stroke(McpHost* h, const char* brush, const vec3* path, int n, float radius, float strength, const char* extra,
                          bool* e) {
    char pts[4000], args[4600];
    snprintf(args, sizeof args, "{\"object\":\"Alvo\",\"brush\":\"%s\",\"points\":%s,\"radius\":%g,\"strength\":%g%s}", brush,
             mcp_t_flat_list(path, n, pts, sizeof pts), radius, strength, extra ? extra : "");
    return mcp_t_tool(h, "sculpt_stroke", args, e);
}

// The call fails with `words`; the mesh (positions, mask, colors) and the undo history stay.
static void mcp_t_sculpt_refused(McpHost* h, const Mesh* m, const char* tool, const char* args, const char* words) {
    vec3* before = mcp_t_positions(m);
    const float* mask = sculpt_mask(m);
    double sum = 0;
    for (uint32_t v = 0; mask && v < m->vert_count; v++) sum += mask[v];
    int steps = g_mcp_undos;
    uint32_t revision = m->revision;
    mcp_t_view_refused(h, tool, args, words);
    double sum2 = 0;
    mask = sculpt_mask(m);
    for (uint32_t v = 0; mask && v < m->vert_count; v++) sum2 += mask[v];
    CHECK(before && !memcmp(before, m->co, sizeof *before * m->vert_count) && sum == sum2 && g_mcp_undos == steps &&
              m->revision == revision,
          "recusada não muda nada nem faz passo: %s", args);
    free(before);
}

static vec3 mcp_t_on_sphere(float x, float y) { return v3(x, y, sqrtf(1.0f - x * x - y * y)); }

static void test_mcp_sculpt_draw(void) {
    printf("MCP: sculpt_stroke draw (o lugar certo, a altura, a topologia, Scene.sculpt, desfazer)\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, true, 48);
    if (!m) return;
    SculptSettings* mine = sculpt_settings_get(&s), *copy = malloc(sizeof *copy);
    CHECK(mine && copy, "as configurações da pessoa");
    if (!mine || !copy) return;
    mine->symmetry = 7;
    mine->tool = SB_GRAB;
    mine->brush[SB_DRAW].strength = 0.9f;
    memcpy(copy, mine, sizeof *copy);
    vec3* before = mcp_t_positions(m);
    McpTState u = mcp_t_state(&s);
    uint64_t hash = mcp_t_mesh_hash(m), topology = mcp_t_topology(m);
    uint32_t topo = m->topo_stamp, rebuilds = g_mesh_rebuild_count;
    double volume = mcp_t_volume(&h, "Alvo");
    vec3 path[9];
    for (int i = 0; i < 9; i++) path[i] = mcp_t_on_sphere(-0.4f + 0.1f * (float)i, 0);
    bool e = false;
    char* t = mcp_t_stroke(&h, "draw", path, 9, 0.25f, 0.5f, NULL, &e);
    CHECK(!e, "draw: %s", t);
    uint32_t outside = 0, moved = mcp_t_moved(m, before, path, 9, 0.28f, &outside);
    uint32_t top = mcp_t_nearest(before, m->vert_count, v3(0, 0, 1));
    float rise = v3_len(m->co[top]) - v3_len(before[top]);
    float expect = 0.25f * 0.5f * 0.5f; // strength^2 x radius
    CHECK(rise > 0.7f * expect && rise < 1.3f * expect, "o topo sobe ~força^2 x raio: %.4f (esperado %.4f)", rise, expect);
    CHECK(moved > 50 && outside == 0, "só perto do traço: %u movidos, %u fora", moved, outside);
    CHECK(fabs(mcp_t_answer_num(t, "moved") - moved) < 0.5 && mcp_t_answer_num(t, "dabs") >= 16 &&
              mcp_t_answer_num(t, "max_move") >= rise - 1e-4,
          "a resposta conta o que mudou (%u): %s", moved, t);
    CHECK(strstr(t, "\"max_at\":[") && strstr(t, "\"bounds\":") && strstr(t, "\"topo\":"), "onde e a caixa: %s", t);
    free(t);
    double volume2 = mcp_t_volume(&h, "Alvo");
    CHECK(volume2 > volume + 0.003, "measure: o volume cresce (%.4f -> %.4f)", volume, volume2);
    char why[200] = "";
    CHECK(mcp_mesh_check(m, why, sizeof why) && m->topo_stamp == topo && mcp_t_topology(m) == topology &&
              g_mesh_rebuild_count == rebuilds,
          "malha válida, mesmos índices, nenhuma reconstrução (%s)", why);
    CHECK(g_mcp_undos == 1, "1 passo (%d)", g_mcp_undos);
    CHECK(sculpt_settings_get(&s) == mine && !memcmp(mine, copy, sizeof *copy), "Scene.sculpt intacto");
    McpTState after = mcp_t_state(&s);
    uint64_t hash2 = mcp_t_mesh_hash(m);
    mcp_t_state_restore(&s, &u);
    CHECK(mcp_t_mesh_hash(m) == hash, "desfazer volta a malha");
    mcp_t_state_restore(&s, &after);
    CHECK(mcp_t_mesh_hash(m) == hash2 && hash2 != hash, "refazer traz o traço");
    mcp_t_state_restore(&s, &u);
    // one point: one dab, a fifth of a stroke's height (Blender's Adjust Strength for Spacing)
    vec3 one = v3(0, 0, 1);
    t = mcp_t_stroke(&h, "draw", &one, 1, 0.3f, 1.0f, NULL, &e);
    rise = v3_len(m->co[top]) - 1.0f;
    CHECK(!e && mcp_t_answer_num(t, "dabs") == 1 && rise > 0.04f && rise < 0.08f, "1 ponto = 1 dab: sobe %.4f: %s", rise, t);
    free(t);
    mcp_t_state_restore(&s, &u);
    t = mcp_t_stroke(&h, "draw", path, 9, 0.25f, 0.5f, ",\"invert\":true", &e);
    CHECK(!e && v3_len(m->co[top]) < 1.0f - 0.7f * expect, "invert afunda: %.4f", v3_len(m->co[top]) - 1.0f);
    free(t);
    // a pressure of 0 at every point: nothing moves, no undo step
    mcp_t_state_restore(&s, &u);
    int steps = g_mcp_undos;
    t = mcp_t_stroke(&h, "draw", path, 2, 0.25f, 0.5f, ",\"pressure\":[0,0]", &e);
    CHECK(!e && g_mcp_undos == steps && strstr(t, "nothing changed") && mcp_t_mesh_hash(m) == hash, "sem pressão: sem passo: %s", t);
    free(t);
    mcp_t_state_free(&u);
    mcp_t_state_free(&after);
    free(before);
    free(copy);
    scene_clear(&s);
}

static void test_mcp_sculpt_brushes(void) {
    printf("MCP: cada pincel da lista muda a malha perto do traço\n");
    static const char* ids[] = { "draw", "draw_sharp", "clay", "clay_strips", "clay_thumb", "layer", "inflate", "blob", "crease",
                                 "smooth", "flatten", "fill", "scrape", "pinch", "grab", "snake_hook", "thumb", "nudge",
                                 "elastic_deform", "mask", "paint" };
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, true, 40);
    if (!m) return;
    McpTState u = mcp_t_state(&s);
    uint64_t hash = mcp_t_mesh_hash(m), topology = mcp_t_topology(m);
    vec3* before = mcp_t_positions(m);
    for (int k = 0; k < (int)(sizeof ids / sizeof *ids); k++) {
        int type = sculpt_brush_from_id(ids[k]);
        CHECK(type >= 0 && mcp_sculpt_brush_ok(type), "%s está na lista", ids[k]);
        bool grab = type >= 0 && mcp_sculpt_grab_like(type);
        vec3 path[5];
        int n = 5;
        for (int i = 0; i < 5; i++) path[i] = mcp_t_on_sphere(-0.2f + 0.1f * (float)i, 0.05f);
        if (grab) path[0] = mcp_t_on_sphere(0, 0), path[1] = v3(0.15f, 0, 1.15f), n = 2;
        if (!strcmp(ids[k], "snake_hook") || !strcmp(ids[k], "thumb") || !strcmp(ids[k], "nudge"))
            path[1] = v3(0.2f, 0, 1.05f);
        int steps = g_mcp_undos;
        bool e = false;
        char* t = mcp_t_stroke(&h, ids[k], path, n, 0.35f, 0.8f, type == SB_PAINT ? ",\"color\":[1,0,0]" : NULL, &e);
        char why[200] = "";
        bool valid = mcp_mesh_check(m, why, sizeof why) && mcp_t_topology(m) == topology;
        uint32_t outside = 0;
        // snake hook drags what is under the moving brush; the kelvinlet of elastic deform reaches everything
        bool follows = !strcmp(ids[k], "snake_hook") || !strcmp(ids[k], "thumb") || !strcmp(ids[k], "nudge"); // act where the brush is now
        float reach = !strcmp(ids[k], "clay_strips") ? 0.8f : follows ? 0.6f : 0.4f;
        uint32_t moved = mcp_t_moved(m, before, type == SB_ELASTIC_DEFORM ? NULL : path, grab ? 1 : n, reach, &outside);
        CHECK(!e && valid && g_mcp_undos == steps + 1, "%s: um passo, malha válida %s: %.300s", ids[k], why, t);
        if (type == SB_MASK) {
            const float* mask = sculpt_mask(m);
            uint32_t top = mcp_t_nearest(before, m->vert_count, v3(0, 0, 1));
            uint32_t bottom = mcp_t_nearest(before, m->vert_count, v3(0, 0, -1));
            CHECK(moved == 0 && mask && mask[top] > 0.5f && mask[bottom] == 0 && mcp_t_answer_num(t, "mask_changed") > 20,
                  "mask: pinta a máscara sem mover: %s", t);
        } else if (type == SB_PAINT) {
            const float* c = sculpt_polypaint_colors(m);
            uint32_t top = mcp_t_nearest(before, m->vert_count, v3(0, 0, 1));
            uint32_t bottom = mcp_t_nearest(before, m->vert_count, v3(0, 0, -1));
            CHECK(moved == 0 && c && c[top * 4 + 1] < 0.5f && c[bottom * 4 + 1] == 1.0f && mcp_t_answer_num(t, "painted") > 20,
                  "paint: pinta o ponto sem mover: %s", t);
        } else {
            CHECK(moved > 10 && outside == 0, "%s: %u movidos, %u longe do traço", ids[k], moved, outside);
        }
        free(t);
        mcp_t_state_restore(&s, &u);
        CHECK(mcp_t_mesh_hash(m) == hash, "%s desfeito", ids[k]);
    }
    free(before);
    mcp_t_state_free(&u);
    scene_clear(&s);
}

static void test_mcp_sculpt_grab_symmetry(void) {
    printf("MCP: grab leva o ponto; simetria só quando pedida; espaço do mundo\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, false, 40);
    if (!m) return;
    McpTState u = mcp_t_state(&s);
    vec3* before = mcp_t_positions(m);
    uint32_t mid = mcp_t_nearest(before, m->vert_count, v3(0, 0, 0));
    vec3 path[3] = { v3(0, 0, 0.02f), v3(0, 0, 0.17f), v3(0, 0, 0.32f) };
    bool e = false;
    char* t = mcp_t_stroke(&h, "grab", path, 3, 0.4f, 1.0f, NULL, &e);
    CHECK(!e && v3_len(v3_sub(m->co[mid], v3(0, 0, 0.3f))) < 1e-3f, "grab leva o ponto agarrado pelo caminho: %g %g %g %s", m->co[mid].x,
          m->co[mid].y, m->co[mid].z, t);
    free(t);
    mcp_t_state_restore(&s, &u);
    vec3 at = v3(0.5f, 0.2f, 0);
    uint32_t a = mcp_t_nearest(before, m->vert_count, at), b = mcp_t_nearest(before, m->vert_count, v3(-0.5f, 0.2f, 0));
    t = mcp_t_stroke(&h, "draw", &at, 1, 0.3f, 1.0f, NULL, &e);
    CHECK(!e && m->co[a].z > 0.03f && m->co[b].z == 0, "sem simetria: só um lado (%g, %g)", m->co[a].z, m->co[b].z);
    free(t);
    mcp_t_state_restore(&s, &u);
    t = mcp_t_stroke(&h, "draw", &at, 1, 0.3f, 1.0f, ",\"symmetry\":\"x\"", &e);
    CHECK(!e && m->co[a].z > 0.03f && fabsf(m->co[a].z - m->co[b].z) < 1e-6f, "simetria x: espelhado (%g, %g) %s", m->co[a].z, m->co[b].z,
          t);
    uint32_t outside = 0;
    vec3 two[2] = { at, v3(-0.5f, 0.2f, 0) };
    uint32_t n_two = 0;
    for (uint32_t v = 0; v < m->vert_count; v++)
        if (v3_len(v3_sub(m->co[v], before[v])) > 1e-7f)
            n_two++, outside += v3_len(v3_sub(before[v], two[0])) > 0.3f && v3_len(v3_sub(before[v], two[1])) > 0.3f;
    CHECK(n_two > 10 && !outside, "só nos dois lugares (%u, %u fora)", n_two, outside);
    free(t);
    mcp_t_state_restore(&s, &u);
    // the object placed and scaled by 2: points and radius in the scene's meters
    int obj = mcp_t_find(&s, "Alvo");
    s.objects[obj].loc = v3(10, 0, 0);
    s.objects[obj].scale = v3(2, 2, 2);
    vec3 w = v3(11.0f, 0.4f, 0);
    t = mcp_t_stroke(&h, "draw", &w, 1, 0.6f, 1.0f, ",\"space\":\"world\"", &e);
    CHECK(!e && m->co[a].z > 0.03f && m->co[a].z < 0.09f && m->co[b].z == 0 && strstr(t, "\"space\":\"world\""),
          "no mundo: %g (raio 0,6 vira 0,3 na malha) %s", m->co[a].z, t);
    CHECK(fabs(mcp_t_answer_num(t, "max_move") - 2.0 * m->co[a].z) < 0.02, "max_move em metros da cena: %s", t);
    free(t);
    free(before);
    mcp_t_state_free(&u);
    scene_clear(&s);
}

static void test_mcp_sculpt_mask(void) {
    printf("MCP: sculpt_mask (esfera, vértices, operações) e a máscara protege\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, false, 40);
    if (!m) return;
    McpTState clean = mcp_t_state(&s);
    vec3* before = mcp_t_positions(m);
    uint32_t rebuilds = g_mesh_rebuild_count;
    bool e = false;
    char* t = mcp_t_tool(&h, "sculpt_mask",
                         "{\"object\":\"Alvo\",\"sphere\":{\"center\":[0.3,0,0],\"radius\":0.3,\"hardness\":1}}", &e);
    const float* mask = sculpt_mask(m);
    uint32_t in = 0, wrong = 0;
    for (uint32_t v = 0; mask && v < m->vert_count; v++) {
        bool inside = v3_len(v3_sub(m->co[v], v3(0.3f, 0, 0))) < 0.3f - 1e-5f;
        in += inside;
        wrong += mask[v] != (inside ? 1.0f : 0.0f);
    }
    CHECK(!e && mask && in > 20 && wrong == 0 && g_mcp_undos == 1 && fabs(mcp_t_answer_num(t, "changed") - in) < 0.5 &&
              fabs(mcp_t_answer_num(t, "masked") - in) < 0.5,
          "a esfera: %u dentro, %u errados: %s", in, wrong, t);
    free(t);
    McpTState masked = mcp_t_state(&s);
    // the mask protects from a stroke over it
    vec3 path[2] = { v3(-0.3f, 0, 0), v3(0.6f, 0, 0) };
    t = mcp_t_stroke(&h, "draw", path, 2, 0.25f, 1.0f, NULL, &e);
    uint32_t protected_moved = 0, free_moved = 0;
    for (uint32_t v = 0; v < m->vert_count; v++) {
        bool moved = v3_len(v3_sub(m->co[v], before[v])) > 1e-7f;
        if (v3_len(v3_sub(before[v], v3(0.3f, 0, 0))) < 0.3f - 1e-5f) protected_moved += moved;
        else free_moved += moved;
    }
    CHECK(!e && protected_moved == 0 && free_moved > 30, "máscara protege: %u protegidos movidos, %u livres movidos: %s", protected_moved,
          free_moved, t);
    free(t);
    mcp_t_state_restore(&s, &masked);
    // undo of the first call: no mask; redo: the mask again
    mcp_t_state_restore(&s, &clean);
    mask = sculpt_mask(m);
    uint32_t left = 0;
    for (uint32_t v = 0; mask && v < m->vert_count; v++) left += mask[v] != 0;
    CHECK(left == 0, "desfazer tira a máscara (%u)", left);
    mcp_t_state_restore(&s, &masked);
    CHECK(sculpt_mask(m) && sculpt_mask(m)[mcp_t_nearest(m->co, m->vert_count, v3(0.3f, 0, 0))] == 1.0f, "refazer traz a máscara");
    // operations
    int steps = g_mcp_undos;
    uint32_t revision = m->sd->revision;
    mcp_t_has(&h, "inverter", "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"invert\"}", (const char* const[]){ "\"changed\":1681", NULL });
    CHECK(m->sd->revision == revision + 1 && g_mcp_undos == steps + 1, "revisão e passo: %u %d", m->sd->revision - revision, g_mcp_undos - steps);
    mcp_t_has(&h, "limpar", "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"clear\"}", (const char* const[]){ "\"masked\":0", NULL });
    steps = g_mcp_undos;
    mcp_t_has(&h, "limpar de novo: nada", "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"clear\"}",
              (const char* const[]){ "\"changed\":0", "nothing changed", NULL });
    CHECK(g_mcp_undos == steps, "sem mudança, sem passo");
    // by vertices: set, add (max), subtract (min)
    mcp_t_has(&h, "vértices", "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[0,1,2],\"values\":[0.25,0.5,1]}",
              (const char* const[]){ "\"changed\":3", "\"masked\":3", NULL });
    mask = sculpt_mask(m);
    CHECK(mask && mask[0] == 0.25f && mask[1] == 0.5f && mask[2] == 1.0f && mask[3] == 0, "os valores pedidos");
    mcp_t_has(&h, "somar (máximo)", "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[0,2],\"value\":0.75,\"mode\":\"add\"}",
              (const char* const[]){ "\"changed\":1", NULL });
    mcp_t_has(&h, "tirar", "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[1,2],\"value\":0.75,\"mode\":\"subtract\"}",
              (const char* const[]){ "\"changed\":2", NULL });
    mask = sculpt_mask(m);
    CHECK(mask && mask[0] == 0.75f && mask[1] == 0.25f && mask[2] == 0.25f, "add e subtract: %g %g %g", mask ? mask[0] : -1,
          mask ? mask[1] : -1, mask ? mask[2] : -1);
    mcp_t_has(&h, "crescer", "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"grow\"}", (const char* const[]){ "\"changed\":", NULL });
    static const char* ops[] = { "fill", "smooth", "sharpen", "shrink", "contrast_up", "contrast_down", "cavity" };
    for (int i = 0; i < 7; i++) {
        char args[120];
        snprintf(args, sizeof args, "{\"object\":\"Alvo\",\"op\":\"%s\"}", ops[i]);
        mcp_t_has(&h, ops[i], "sculpt_mask", args, (const char* const[]){ "\"masked\":", NULL });
    }
    CHECK(g_mesh_rebuild_count == rebuilds && !memcmp(before, m->co, sizeof *before * m->vert_count), "máscara não move nem reconstrói");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\"}", "exactly one of");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"invert\",\"verts\":[0]}", "exactly one of");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"blur\"}", "contrast_up");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[0,999999],\"value\":1}", "0 to 1680");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[0,1],\"values\":[1]}", "one per vertex");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[0],\"value\":2}", "0 to 1");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"verts\":[0],\"value\":1,\"topo\":1}", "get_mesh again");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"sphere\":{\"center\":[0,0,0]}}", "radius");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"sphere\":{\"center\":[0,0,0],\"radius\":1,\"hard\":1}}", "hard");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"invert\",\"mode\":\"add\"}", "mode");
    // the pure part, directly: a soft sphere fades
    uint32_t changed = mcp_mask_sphere(m, v3(0, 0, 0), 0.5f, 0.8f, 0.0f, MCP_MASK_SET);
    mask = sculpt_mask(m);
    uint32_t mid = mcp_t_nearest(m->co, m->vert_count, v3(0, 0, 0)), half = mcp_t_nearest(m->co, m->vert_count, v3(0.25f, 0, 0));
    CHECK(changed > 0 && mask && fabsf(mask[mid] - 0.8f) < 1e-5f && fabsf(mask[half] - 0.4f) < 1e-4f, "decaimento suave: %g %g",
          mask ? mask[mid] : -1, mask ? mask[half] : -1);
    free(before);
    mcp_t_state_free(&clean);
    mcp_t_state_free(&masked);
    scene_clear(&s);
}

static void test_mcp_sculpt_refusals(void) {
    printf("MCP: sculpt_stroke recusas que ensinam, limites de trabalho, shape keys, ver a mudança\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, true, 40);
    if (!m) return;
#define STROKE "{\"object\":\"Alvo\",\"brush\":\"draw\",\"radius\":0.1,"
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1, 0,0,1.5]}", "points[1] is 0.5");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1, 0,0,1.5]}", "from the surface (radius 0.1)");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1, 0,0,1.5]}", "raycast");
    // both ends on the sphere, the straight line between them through its inside
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[1,0,0, -1,0,0]}", "add points");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0]}", "\"points\"");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[]}", "\"points\"");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"pressure\":[1,1]}", "pressure");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"pressure\":[2]}", "0 to 1");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"strength\":11}", "strength");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"strength\":-1}", "invert");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"spacing\":0.001}", "spacing");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"hardness\":2}", "hardness");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"symmetry\":\"w\"}", "symmetry");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"dyntopo\":{\"detail\":0.01}}", "dyntopo");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"color\":[1,0,0]}", "color");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1],\"topo\":1}", "get_mesh again");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", "{\"object\":\"Alvo\",\"brush\":\"draw\",\"points\":[0,0,1]}", "radius");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", "{\"object\":\"Alvo\",\"brush\":\"draw\",\"points\":[0,0,1],\"radius\":0}", "radius");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", "{\"object\":\"Alvo\",\"brush\":\"pose\",\"points\":[0,0,1],\"radius\":0.1}", "clay_strips");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", "{\"object\":\"Alvo\",\"brush\":\"nada\",\"points\":[0,0,1],\"radius\":0.1}", "elastic_deform");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", "{\"object\":\"Alvo\",\"brush\":\"grab\",\"points\":[0,0,1],\"radius\":0.1}", "2 points");
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke",
                         "{\"object\":\"Alvo\",\"brush\":\"grab\",\"points\":[0,0,1.6, 0,0,2],\"radius\":0.1}", "points[0] is 0.6");
    // 3000 turns around the sphere: more dabs than one call takes
    {
        size_t cap = 400000, len = 0;
        char* a = malloc(cap);
        len += (size_t)snprintf(a + len, cap - len, "{\"object\":\"Alvo\",\"brush\":\"draw\",\"radius\":0.5,\"spacing\":0.02,\"points\":[1,0,0");
        for (int i = 1; i < 4000; i++) {
            float x = (float)i * 0.5f;
            len += (size_t)snprintf(a + len, cap - len, ",%.5f,%.5f,0", cosf(x), sinf(x));
        }
        snprintf(a + len, cap - len, "]}");
        mcp_t_sculpt_refused(&h, m, "sculpt_stroke", a, "larger spacing");
        // under the dab limit, but each dab covers the whole sphere, mirrored 8 times
        len = (size_t)snprintf(a, cap, "{\"object\":\"Alvo\",\"brush\":\"draw\",\"radius\":3,\"spacing\":0.02,\"symmetry\":\"xyz\",\"points\":[1,0,0");
        for (int i = 1; i < 4000; i++) {
            float x = (float)i * 0.5f;
            len += (size_t)snprintf(a + len, cap - len, ",%.5f,%.5f,0", cosf(x), sinf(x));
        }
        snprintf(a + len, cap - len, "]}");
        double t0 = tl_time_seconds();
        mcp_t_sculpt_refused(&h, m, "sculpt_stroke", a, "vertex updates");
        CHECK(tl_time_seconds() - t0 < 5.0, "a recusa é rápida: %.2f s", tl_time_seconds() - t0);
        free(a);
    }
    h.access = MCP_ACCESS_READ;
    mcp_t_sculpt_refused(&h, m, "sculpt_stroke", STROKE "\"points\":[0,0,1]}", "read only");
    mcp_t_sculpt_refused(&h, m, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"fill\"}", "read only");
    h.access = MCP_ACCESS_EDIT;
    bool e = false;
    free(mcp_t_tool(&h, "create_object", "{\"type\":\"camera\",\"name\":\"Cam\"}", &e));
    g_mcp_undos = 0;
    mcp_t_view_refused(&h, "sculpt_stroke", "{\"object\":\"Cam\",\"brush\":\"draw\",\"points\":[0,0,1],\"radius\":0.1}", "not a mesh");
    // shape keys keep their offsets: the Basis is sculpted, the answer warns
    free(mcp_t_tool(&h, "shape_keys", "{\"object\":\"Alvo\",\"add\":[{\"name\":\"Alto\",\"offsets\":{\"verts\":[0],\"d\":[0,0,1]}}]}", &e));
    CHECK(!e && m->sk && m->sk->count == 2 && m->sk->keys[1].n == 1, "a shape key");
    vec3 off = m->sk && m->sk->count == 2 && m->sk->keys[1].n == 1 ? m->sk->keys[1].d[0] : v3(0, 0, 0);
    mcp_t_has(&h, "aviso das shape keys", "sculpt_stroke", STROKE "\"points\":[0,0,1],\"strength\":1}",
              (const char* const[]){ "\"warnings\":[", "Basis", NULL });
    CHECK(m->sk && m->sk->keys[1].n == 1 && !memcmp(&off, &m->sk->keys[1].d[0], sizeof off), "o offset da chave fica");
#undef STROKE
    scene_clear(&s);
}

static void test_mcp_sculpt_seen(void) {
    printf("MCP: render_view e measure mostram o traço\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, true, 32);
    if (!m) return;
    bool e = false, e2 = false;
    free(mcp_t_tool(&h, "create_material",
                    "{\"name\":\"Vermelho\",\"base_color\":[0,0,0],\"emission_color\":[1,0,0],\"emission_strength\":1,\"assign_to\":[\"Alvo\"]}", &e));
    free(mcp_t_tool(&h, "set_data", "{\"values\":{\"scene.render.world_strength\":0}}", &e2));
    CHECK(!e && !e2, "vermelho no escuro");
    const char* view = "{\"eye\":[0,-20,0],\"target\":[0,0,0],\"ortho_size\":5,\"max_size\":128,\"samples\":1}";
    char text[2048];
    int w = 0, hh = 0;
    double cx = 0, cy = 0, cy2 = 0;
    uint8_t* img = mcp_t_view(&h, view, &w, &hh, text, sizeof text);
    double cover = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy) : 0;
    free(img);
    double volume = mcp_t_volume(&h, "Alvo");
    vec3 pts[2] = { v3(0, 0, 1), v3(0, 0, 2.2f) };
    char* t = mcp_t_stroke(&h, "grab", pts, 2, 1.0f, 1.0f, NULL, &e);
    CHECK(!e, "puxar o topo: %s", t);
    free(t);
    img = mcp_t_view(&h, view, &w, &hh, text, sizeof text);
    double cover2 = img && w == 128 && hh == 128 ? mcp_t_cover(img, w, 128, 0, 0, false, &cx, &cy2) : 0;
    free(img);
    double volume2 = mcp_t_volume(&h, "Alvo");
    CHECK(cover > 0.05 && cover2 > cover * 1.1 && cy2 > cy + 0.03, "render_view: cobre %.3f -> %.3f, sobe %.3f -> %.3f", cover, cover2, cy, cy2);
    CHECK(volume2 > volume * 1.05, "measure: volume %.3f -> %.3f", volume, volume2);
    scene_clear(&s);
}

static void test_mcp_sculpt_pure(void) {
    printf("MCP: pontos viram dabs\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, false, 20);
    if (!m) return;
    SculptSession* ss = sculpt_session_create(m, 0, false);
    CHECK(ss != NULL, "a sessão");
    if (!ss) return;
    vec3 hit, no;
    uint32_t tri = 0;
    CHECK(mcp_sculpt_snap(ss, v3(0.23f, 0.31f, 0.15f), 0.2f, &hit, &no, &tri) && v3_len(v3_sub(hit, v3(0.23f, 0.31f, 0))) < 1e-5f &&
              no.z > 0.999f && tri < ss->tri_count,
          "o ponto da superfície: %g %g %g", hit.x, hit.y, hit.z);
    CHECK(mcp_sculpt_snap(ss, v3(1.1f, 0, 0), 0.2f, &hit, &no, &tri) && v3_len(v3_sub(hit, v3(1, 0, 0))) < 1e-5f, "a borda");
    CHECK(!mcp_sculpt_snap(ss, v3(0, 0, 0.3f), 0.2f, &hit, &no, &tri), "longe: nada");
    McpSculptPlan p;
    vec3 line[2] = { v3(-0.5f, 0, 0.01f), v3(0.5f, 0, 0.01f) };
    float pr[2] = { 0, 1 };
    bool ok = mcp_sculpt_plan(ss, line, pr, 2, 0.1f, 0.5f, false, 0, &p); // 0.5 of the 0.2 diameter: a dab each 0.1
    CHECK(ok && p.count == 11 && p.far_point == UINT32_MAX, "11 dabs: %u", p.count);
    if (ok && p.count == 11)
        CHECK(fabsf(p.dabs[5].location.x) < 1e-5f && p.dabs[5].location.z == 0 && fabsf(p.dabs[5].pressure - 0.5f) < 1e-4f &&
                  p.dabs[5].view_dir.z < -0.999f && p.dabs[5].radius == 0.1f && fabsf(p.dabs[5].pixel_size - 0.002f) < 1e-6f,
              "o do meio: x %g, pressão %g", p.dabs[5].location.x, p.dabs[5].pressure);
    mcp_sculpt_plan_free(&p);
    vec3 pull[2] = { v3(0, 0, 0), v3(0, 0, 0.55f) };
    ok = mcp_sculpt_plan(ss, pull, NULL, 2, 0.1f, 0.5f, true, 0, &p);
    vec3 total = v3(0, 0, 0);
    for (uint32_t i = 0; ok && i < p.count; i++) total = v3_add(total, p.dabs[i].delta);
    CHECK(ok && p.count == 7 && fabsf(total.z - 0.55f) < 1e-5f && p.dabs[0].delta.z == 0, "grab chega ao fim: %u dabs, %g", p.count, total.z);
    mcp_sculpt_plan_free(&p);
    vec3 far[3] = { v3(0, 0, 0), v3(0.1f, 0, 0), v3(0.1f, 0, 0.9f) };
    ok = mcp_sculpt_plan(ss, far, NULL, 3, 0.1f, 0.5f, false, 0, &p);
    CHECK(!ok && p.far_point == 2 && fabsf(p.far_dist - 0.9f) < 1e-4f && !p.dabs, "o ponto longe: %u %g", p.far_point, p.far_dist);
    mcp_sculpt_plan_free(&p);
    sculpt_session_free(ss);
    scene_clear(&s);
}

static void test_mcp_sculpt_big(void) {
    printf("MCP: sculpt_stroke numa malha de ~200 mil vértices\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, true, 183);
    if (!m) return;
    CHECK(m->vert_count > 200000, "%u vértices", m->vert_count);
    // an arc of 0.995 m: 200 dabs with a radius of 0.05 spaced 0.05 of the diameter
    vec3 path[21];
    for (int i = 0; i < 21; i++) {
        float a = -0.4975f + 0.995f / 20.0f * (float)i;
        path[i] = v3(sinf(a), 0, cosf(a));
    }
    double best = 1e30, mask_best = 1e30;
    uint32_t rebuilds = g_mesh_rebuild_count;
    char* t = NULL;
    bool e = false;
    for (int k = 0; k < 3; k++) {
        free(t);
        double t0 = tl_time_seconds();
        t = mcp_t_stroke(&h, "draw", path, 21, 0.05f, 0.5f, ",\"spacing\":0.05", &e);
        double dt = tl_time_seconds() - t0;
        if (dt < best) best = dt;
        t0 = tl_time_seconds();
        bool e2 = false;
        free(mcp_t_tool(&h, "sculpt_mask", k & 1 ? "{\"object\":\"Alvo\",\"op\":\"fill\"}" : "{\"object\":\"Alvo\",\"op\":\"invert\"}", &e2));
        dt = tl_time_seconds() - t0;
        if (dt < mask_best) mask_best = dt;
        CHECK(!e2, "sculpt_mask na malha grande");
        free(mcp_t_tool(&h, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"clear\"}", &e2));
    }
    printf("    (sculpt_stroke: %u vértices, %.0f dabs, %.0f movidos em %.3f s; sculpt_mask op em %.3f s)\n", m->vert_count,
           mcp_t_answer_num(t, "dabs"), mcp_t_answer_num(t, "moved"), best, mask_best);
    CHECK(!e && mcp_t_answer_num(t, "dabs") >= 199 && best < 2.0 && mask_best < 2.0 && g_mesh_rebuild_count == rebuilds,
          "200 dabs em 200 mil: %.3f s: %s", best, t);
    free(t);
    scene_clear(&s);
}

static void test_mcp_sculpt_filter(void) {
    printf("MCP: sculpt_filter (suavizar, inflar, a máscara protege, desfazer, recusas)\n");
    static Scene s;
    McpHost h;
    Mesh* m = mcp_t_sculpt_scene(&s, &h, true, 24);
    if (!m) return;
    McpTState u = mcp_t_state(&s);
    vec3* before = mcp_t_positions(m);
    int mi = s.objects[mcp_t_find(&s, "Alvo")].mesh;
    uint64_t hash = mcp_t_mesh_hash(m), topology = mcp_t_topology(m);
    uint32_t topo = m->topo_stamp, rebuilds = g_mesh_rebuild_count;
    double volume = mcp_t_volume(&h, "Alvo");
    bool e = false;
    char* t = mcp_t_tool(&h, "sculpt_filter", "{\"object\":\"Alvo\",\"type\":\"inflate\",\"strength\":0.3}", &e);
    double grown = mcp_t_volume(&h, "Alvo");
    CHECK(!e && grown > volume * 1.05 && g_mcp_undos == 1 && mcp_t_answer_num(t, "moved") == m->vert_count &&
              m->topo_stamp == topo && mcp_t_topology(m) == topology && g_mesh_rebuild_count == rebuilds,
          "inflar: volume %g -> %g: %s", volume, grown, t);
    free(t);
    CHECK(mcp_t_restores(&s, mi, &u, hash), "desfazer volta as posições");
    t = mcp_t_tool(&h, "sculpt_filter", "{\"object\":\"Alvo\",\"type\":\"smooth\",\"strength\":1,\"iterations\":20}", &e);
    double smoothed = mcp_t_volume(&h, "Alvo");
    CHECK(!e && smoothed < volume * 0.999 && smoothed > volume * 0.5 && mcp_t_topology(m) == topology, "suavizar: %g -> %g: %s", volume,
          smoothed, t);
    free(t);
    mcp_t_state_restore(&s, &u);
    free(mcp_t_tool(&h, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"fill\"}", &e));
    int steps = g_mcp_undos;
    mcp_t_has(&h, "tudo mascarado", "sculpt_filter", "{\"object\":\"Alvo\",\"type\":\"inflate\",\"strength\":0.3}",
              (const char* const[]){ "\"moved\":0", "nothing changed", NULL });
    CHECK(g_mcp_undos == steps && !memcmp(before, m->co, sizeof *before * m->vert_count), "máscara protege, sem passo");
#define FILTER "{\"object\":\"Alvo\",\"type\":"
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"blur\"}", "surface_smooth");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", "{\"object\":\"Alvo\"}", "surface_smooth");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"smooth\",\"iterations\":101}", "1 to 100");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"smooth\",\"iterations\":2.5}", "1 to 100");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"inflate\",\"iterations\":3}", "iterations");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"inflate\",\"strength\":11}", "-10 to 10");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"erase_displacement\"}", "multires");
    mcp_t_sculpt_refused(&h, m, "sculpt_filter", FILTER "\"smooth\",\"topo\":987654321}", "get_mesh again");
#undef FILTER
    free(before);
    mcp_t_state_free(&u);
    scene_clear(&s);
}

// The voxel_size an error suggests ("... use voxel_size 0.0123 or larger").
static double mcp_t_suggested_voxel(const char* text) {
    const char* p = text ? strstr(text, "use voxel_size ") : NULL;
    return p ? atof(p + 15) : 0.0;
}

static void test_mcp_sculpt_remesh(void) {
    printf("MCP: remesh (fechada, volume, índices, o que se perde, desfazer, limites antes de rodar)\n");
    static Scene s;
    McpHost h;
    scene_init_empty(&s);
    h = mcp_t_host(&s, MCP_ACCESS_EDIT);
    char* args = mcp_t_sphere_args("Alvo", 1); // a cube of side 2 / sqrt(3)
    bool e = false;
    free(mcp_t_tool(&h, "create_mesh", args, &e));
    free(args);
    int obj = mcp_t_find(&s, "Alvo");
    CHECK(!e && obj >= 0, "o cubo");
    if (e || obj < 0) return;
    int mi = s.objects[obj].mesh;
    Mesh* m = &s.meshes[mi];
    // UVs, a vertex group, a mask: what the remesh drops and keeps
    mesh_uv_map_add(m, "UVMap");
    int g = mesh_vgroup_add(m, "Grupo");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, 1.0f);
    free(mcp_t_tool(&h, "sculpt_mask", "{\"object\":\"Alvo\",\"op\":\"fill\"}", &e));
    g_mcp_undos = 0;
    double volume = mcp_t_volume(&h, "Alvo");
    McpTState u = mcp_t_state(&s);
    uint64_t hash = mcp_t_mesh_hash(m), topology = mcp_t_topology(m);
    uint32_t topo = m->topo_stamp;
    char* t = mcp_t_tool(&h, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.05}", &e);
    m = &s.meshes[mi];
    McpMeshMeasure me;
    bool measured = mcp_mesh_measure(m, NULL, &me);
    const float* mask = sculpt_mask(m);
    CHECK(!e && g_mcp_undos == 1 && m->face_count > 500 && m->topo_stamp != topo && mcp_t_answer_num(t, "topo") == m->topo_stamp,
          "remesh: %u faces: %s", m->face_count, t);
    CHECK(measured && me.closed && me.flipped_edges == 0 && fabs(me.volume - volume) < volume * 0.02,
          "fechada e com o volume: %g -> %g (%u bordas)", volume, me.volume, me.boundary_edges);
    CHECK(t && strstr(t, "\"indices_changed\":true") && strstr(t, "\"lost\":[") && strstr(t, "\"uv\"") && strstr(t, "\"vertex_groups\"") &&
              !strstr(t, "\"mask\"") && strstr(t, "uv_unwrap") && strstr(t, "bind_mesh"),
          "a resposta diz o que mudou e o que se perdeu: %s", t);
    CHECK(m->vgroup_count == 0 && !mesh_has_uv(m) && mask && mask[0] > 0.9f, "sem UV e grupos; a máscara fica");
    free(t);
    CHECK(mcp_t_restores(&s, mi, &u, hash), "desfazer volta a topologia");
    m = &s.meshes[mi];
    CHECK(mcp_t_topology(m) == topology && m->vgroup_count == 1 && mesh_has_uv(m), "com UV e grupo de novo");
    t = mcp_t_tool(&h, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.05,\"keep_mask\":false,\"preserve_volume\":false}", &e);
    m = &s.meshes[mi];
    CHECK(!e && t && strstr(t, "\"mask\"") && !sculpt_mask(m) && fabs(mcp_t_volume(&h, "Alvo") - volume) < volume * 0.1,
          "sem manter a máscara: %s", t);
    free(t);
    mcp_t_state_restore(&s, &u);
    m = &s.meshes[mi];
    // the limits, refused before anything runs
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\"}", "voxel_size");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.00001}", "0.0001");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":-1}", "0.0001");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":50}", "larger than the object");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.05,\"voxels\":1}", "voxels");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.05,\"topo\":987654321}", "get_mesh again");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.0001}", "use voxel_size ");
    double t0 = tl_time_seconds();
    t = mcp_t_tool(&h, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.0001}", &e);
    double refusal = tl_time_seconds() - t0, fits = mcp_t_suggested_voxel(t);
    CHECK(e && refusal < 0.5 && fits > 0.0005 && fits < 0.05, "recusa rápida com sugestão %g (%.3f s): %s", fits, refusal, t);
    free(t);
    char a[200];
    snprintf(a, sizeof a, "{\"object\":\"Alvo\",\"voxel_size\":%.9g}", fits * 0.9);
    mcp_t_sculpt_refused(&h, m, "remesh", a, "use voxel_size ");
    snprintf(a, sizeof a, "{\"object\":\"Alvo\",\"voxel_size\":%.9g}", fits);
    t0 = tl_time_seconds();
    t = mcp_t_tool(&h, "remesh", a, &e);
    double dt = tl_time_seconds() - t0;
    m = &s.meshes[mi];
    printf("    (remesh no limite: voxel %g, %u faces em %.3f s)\n", fits, m->face_count, dt);
    CHECK(!e && m->face_count > MCP_MESH_MAX_FACES / 2 && m->face_count <= MCP_MESH_MAX_FACES + MCP_MESH_MAX_FACES / 20,
          "a sugestão cabe e é justa: %u faces: %.300s", m->face_count, t);
    free(t);
    mcp_t_state_restore(&s, &u);
    m = &s.meshes[mi];
    // shape keys and multires: refused, the mesh stays
    free(mcp_t_tool(&h, "shape_keys", "{\"object\":\"Alvo\",\"add\":[{\"name\":\"sorriso\"}]}", &e));
    CHECK(!e && m->sk, "a shape key");
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.05}", "shape keys");
    shapekeys_free(m->sk);
    m->sk = NULL;
    char err[128] = "";
    CHECK(multires_subdivide(m, MULTIRES_SIMPLE, err, sizeof err), "multires: %s", err);
    mcp_t_sculpt_refused(&h, m, "remesh", "{\"object\":\"Alvo\",\"voxel_size\":0.05}", "Multires");
    mcp_t_state_free(&u);
    scene_clear(&s);
}

static void test_mcp_sculpt_all(void) {
    if (!mcp_tool_find("sculpt_stroke") || !mcp_tool_find("sculpt_mask")) {
        CHECK(false, "as ferramentas sculpt_stroke e sculpt_mask existem");
        return;
    }
    if (!mcp_tool_find("sculpt_filter") || !mcp_tool_find("remesh")) CHECK(false, "as ferramentas sculpt_filter e remesh existem");
    else {
        test_mcp_sculpt_filter();
        test_mcp_sculpt_remesh();
    }
    test_mcp_sculpt_pure();
    test_mcp_sculpt_draw();
    test_mcp_sculpt_brushes();
    test_mcp_sculpt_grab_symmetry();
    test_mcp_sculpt_mask();
    test_mcp_sculpt_refusals();
    test_mcp_sculpt_seen();
    test_mcp_sculpt_big();
}

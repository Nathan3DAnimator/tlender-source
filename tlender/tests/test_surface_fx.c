// Burning, the wet layer and the terrain's splashes and spike limit (S4; tlender_tests burn; included by test_core.c
// after test_smoke.c and test_granular.c: shares their helpers). The burn front (speed, a near circle on a grid,
// faster upward, determinism, earlier frames shown from the same state, a moving ignition object, spreading between
// objects, wetness stopping it, the fuel group), the char and consume modes (faces burnt away, the curl), the fire
// fed into a smoke domain and a fire domain igniting a sheet, the wet layer drying, the layered materials in the render
// (CPU and GPU: char darker, embers bright, the burnt-away part shows what is behind; wet darker), the layer nodes, the
// .tlend; and the terrain: a column of grains standing on the ground does not stretch the surface (it shows as
// grains), impacts throw splashes that land back (volume kept). burn-scene <file> writes the demo scene.
#include "burn.h"
#include "surface_layers.h"

static float sfx_dist2(vec3 a, vec3 b) {
    vec3 d = v3_sub(a, b);
    return v3_dot(d, d);
}

// A flat sheet in the xy plane of size x size m and n x n quads, its vertex group "ignite" at the vertex nearest to `at`
static int sfx_sheet(Scene* s, float size, int n, vec3 loc, vec3 at) {
    int o = scene_add_primitive(s, PRIM_PLANE, loc);
    Mesh* m = &s->meshes[s->objects[o].mesh];
    int refc = m->refcount;
    mesh_free(m);
    mesh_reset(m);
    m->refcount = refc;
    for (int j = 0; j <= n; j++)
        for (int i = 0; i <= n; i++) mesh_add_vert(m, v3(-0.5f * size + size * (float)i / (float)n, -0.5f * size + size * (float)j / (float)n, 0.0f));
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) {
            uint32_t a = (uint32_t)(j * (n + 1) + i);
            uint32_t v[4] = { a, a + 1, a + 2 + (uint32_t)n, a + 1 + (uint32_t)n };
            mesh_add_face(m, v, 4);
        }
    mesh_rebuild(m);
    int g = mesh_vgroup_add(m, "ignite");
    uint32_t best = 0;
    for (uint32_t v = 1; v < m->vert_count; v++)
        if (sfx_dist2(m->co[v], at) < sfx_dist2(m->co[best], at)) best = v;
    m->vgroups[g].w[best] = 1.0f;
    m->weight_revision++;
    return o;
}

static BurnSettings* sfx_burn(Scene* s, int o, int mode) {
    int k = mods_add(s, o, MOD_BURN);
    BurnSettings* b = &s->mods.items[k].burn;
    b->mode = (uint8_t)mode;
    b->noise = 0.0f;
    b->upward = 0.0f;
    b->speed = 0.1f;
    b->sources = BURN_SRC_GROUP;
    b->frame_start = 1;
    b->frame_end = 500;
    return b;
}

static void sfx_goto(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static const float* sfx_attr(Scene* s, int o, const char* name) {
    const Mesh* m = object_eval_mesh(s, &s->objects[o]);
    const MeshAttr* a = m ? mesh_attr_find(m, name) : NULL;
    return a ? a->data : NULL;
}

static void test_burn_front(void) {
    printf("queimar: a frente de fogo\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int o = sfx_sheet(&s, 2.0f, 80, v3(0, 0, 0), v3(0, 0, 0));
    BurnSettings* b = sfx_burn(&s, o, BURN_MODE_CHAR);
    (void)b;
    sfx_goto(&s, 1);
    sfx_goto(&s, 2);
    int n = 0;
    const float* ign = burn_ignition_times(&s, o, &n);
    const Mesh* m = &s.meshes[s.objects[o].mesh];
    CHECK(ign && n == (int)m->vert_count, "o estado tem um tempo por vértice (%d)", n);
    if (!ign) {
        scene_clear(&s);
        return;
    }
    // play to 0.5 s past the start: every vertex the front reached has the time of its distance over the speed
    for (int f = 3; f <= 13; f++) sfx_goto(&s, f);
    ign = burn_ignition_times(&s, o, &n);
    float t = 12.0f / 24.0f, worst_axis = 0.0f, worst_diag = 0.0f;
    int reached = 0, beyond = 0;
    for (int v = 0; v < n; v++) {
        float d = v3_len(m->co[v]);
        if (ign[v] <= t) reached++;
        if (d > 0.1f * t + 0.03f && ign[v] <= t) beyond++;
        bool axis = fabsf(m->co[v].y) < 1e-4f && d > 0.01f && d < 0.05f;
        bool diag = fabsf(fabsf(m->co[v].x) - fabsf(m->co[v].y)) < 1e-4f && d > 0.01f && d < 0.05f;
        if (axis) worst_axis = fmaxf(worst_axis, fabsf(ign[v] - d / 0.1f) / (d / 0.1f));
        if (diag) worst_diag = fmaxf(worst_diag, fabsf(ign[v] - d / 0.1f) / (d / 0.1f));
    }
    CHECK(reached > 4 && beyond == 0, "a frente andou %d vértices, nenhum além de velocidade x tempo", reached);
    CHECK(worst_axis < 0.02f, "nos eixos: tempo = distância / velocidade (erro %.1f%%)", worst_axis * 100.0f);
    CHECK(worst_diag < 0.09f, "na diagonal também (diagonais das faces: quase um círculo, erro %.1f%%)", worst_diag * 100.0f);
    // earlier frames from the same state: frame 7 again equals its first visit
    sfx_goto(&s, 7);
    const float* e7 = sfx_attr(&s, o, "char");
    float* keep = e7 ? malloc(sizeof(float) * (size_t)n) : NULL;
    if (keep) memcpy(keep, e7, sizeof(float) * (size_t)n);
    sfx_goto(&s, 13);
    sfx_goto(&s, 7);
    const float* e7b = sfx_attr(&s, o, "char");
    CHECK(keep && e7b && memcmp(keep, e7b, sizeof(float) * (size_t)n) == 0, "voltar a um quadro mostra o mesmo (sem refazer)");
    free(keep);
    // determinism: a reset plays the same front
    float* first = malloc(sizeof(float) * (size_t)n);
    sfx_goto(&s, 13);
    ign = burn_ignition_times(&s, o, &n);
    memcpy(first, ign, sizeof(float) * (size_t)n);
    burn_reset(&s, o);
    for (int f = 1; f <= 13; f++) sfx_goto(&s, f);
    ign = burn_ignition_times(&s, o, &n);
    CHECK(ign && memcmp(first, ign, sizeof(float) * (size_t)n) == 0, "determinístico (recomeçado: os mesmos tempos)");
    free(first);
    scene_clear(&s);
}

static void test_burn_upward_wet_fuel(void) {
    printf("queimar: sobe mais rápido, a umidade e o combustível\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int o = sfx_sheet(&s, 1.0f, 40, v3(0, 0, 0), v3(0, 0, 0));
    s.objects[o].rot.x = TL_PI * 0.5f; // standing: the sheet's y is up
    Mesh* m = &s.meshes[s.objects[o].mesh];
    // wet on x > 0.2, no fuel on x < -0.2
    float* w = mesh_attr_ensure(m, "wetness", MESH_ATTR_POINT, 1, false);
    int fg = mesh_vgroup_add(m, "fuel");
    for (uint32_t v = 0; v < m->vert_count; v++) {
        w[v] = m->co[v].x > 0.2f ? 1.0f : 0.0f;
        m->vgroups[fg].w[v] = m->co[v].x < -0.2f ? 0.0f : 1.0f;
    }
    mesh_attr_changed(m, "wetness");
    m->weight_revision++;
    BurnSettings* b = sfx_burn(&s, o, BURN_MODE_CHAR);
    b->upward = 0.6f;
    snprintf(b->fuel_group, sizeof b->fuel_group, "fuel");
    for (int f = 1; f <= 60; f++) sfx_goto(&s, f);
    int n;
    const float* ign = burn_ignition_times(&s, o, &n);
    // the time 0.15 m up and 0.15 m down from the start
    float up = 1e30f, down = 1e30f, tnow = 59.0f / 24.0f;
    int wet_burnt = 0, nofuel_burnt = 0;
    for (int v = 0; v < n; v++) {
        vec3 p = m->co[v];
        if (fabsf(p.x) < 1e-4f && fabsf(p.y - 0.15f) < 1e-3f) up = ign[v];
        if (fabsf(p.x) < 1e-4f && fabsf(p.y + 0.15f) < 1e-3f) down = ign[v];
        if (p.x > 0.25f && ign[v] <= tnow) wet_burnt++;
        if (p.x < -0.25f && ign[v] <= tnow) nofuel_burnt++;
    }
    CHECK(up < down * 0.7f, "sobe mais rápido que desce (%.2f s acima, %.2f s abaixo)", up, down);
    CHECK(wet_burnt == 0, "o molhado não pega fogo (%d vértices)", wet_burnt);
    CHECK(nofuel_burnt == 0, "sem combustível não queima (%d vértices)", nofuel_burnt);
    scene_clear(&s);
}

static void test_burn_modes(void) {
    printf("queimar: carbonizar e consumir como papel\n");
    float c, e, bu;
    BurnSettings b;
    burn_settings_defaults(&b);
    b.mode = BURN_MODE_CHAR;
    burn_attrs_at(&b, -1.0f, 1.0f, &c, &e, &bu);
    CHECK(c == 0.0f && e == 0.0f && bu == 0.0f, "antes da frente: nada");
    burn_attrs_at(&b, 0.1f, 1.0f, &c, &e, &bu);
    float e_front = e;
    burn_attrs_at(&b, b.fuel + 10.0f, 1.0f, &c, &e, &bu);
    CHECK(e_front > 0.6f && c > 0.99f && e < 0.05f && bu == 0.0f, "carbonizar: brasa na frente (%.2f), preto e frio depois (%.2f, %.3f)",
          e_front, c, e);
    b.mode = BURN_MODE_CONSUME;
    burn_attrs_at(&b, b.consume_delay * 0.5f, 1.0f, &c, &e, &bu);
    float c_mid = c, b_mid = bu;
    burn_attrs_at(&b, b.consume_delay, 1.0f, &c, &e, &bu);
    float e_edge = e;
    burn_attrs_at(&b, b.consume_delay * 3.0f, 1.0f, &c, &e, &bu);
    CHECK(c_mid > 0.3f && b_mid < 0.01f && e_edge > 0.9f && bu > 0.99f,
          "consumir: escurece antes (%.2f), borda incandescente no furo (%.2f), consumido depois", c_mid, e_edge);
    // a sheet consumed: its faces go, the vertices stay; the edge curls up
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int o = sfx_sheet(&s, 1.0f, 40, v3(0, 0, 0), v3(0, 0, 0));
    BurnSettings* bs = sfx_burn(&s, o, BURN_MODE_CONSUME);
    bs->consume_delay = 0.4f;
    bs->curl = 0.02f;
    sfx_goto(&s, 1);
    uint32_t faces0 = object_eval_mesh(&s, &s.objects[o])->face_count;
    for (int f = 2; f <= 48; f++) sfx_goto(&s, f);
    const Mesh* em = object_eval_mesh(&s, &s.objects[o]);
    float zmax = 0.0f;
    for (uint32_t v = 0; v < em->vert_count; v++) zmax = fmaxf(zmax, em->co[v].z);
    CHECK(em->face_count < faces0 && em->face_count > 0, "faces consumidas saem da malha (%u de %u ficam)", em->face_count, faces0);
    CHECK(zmax > 0.004f && zmax < 0.03f, "a borda que queima enrola para cima (%.3f m)", zmax);
    const float* at = sfx_attr(&s, o, "burn");
    CHECK(at != NULL, "atributo \"burn\" na malha avaliada");
    scene_clear(&s);
}

static void test_burn_sources(void) {
    printf("queimar: um objeto que passa, outros objetos queimando, fumaça\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int a = sfx_sheet(&s, 1.0f, 30, v3(0, 0, 0), v3(-0.5f, 0, 0));
    int b = sfx_sheet(&s, 1.0f, 30, v3(1.03f, 0, 0), v3(0.5f, 0, 0)); // 3 cm apart
    BurnSettings* ba = sfx_burn(&s, a, BURN_MODE_CHAR);
    ba->sources = BURN_SRC_GROUP;
    ba->emit_fire = true;
    BurnSettings* bb = sfx_burn(&s, b, BURN_MODE_CHAR);
    bb->sources = BURN_SRC_SPREAD; // only from the other one's embers
    bb->catch_distance = 0.06f;
    bool b_burns = false;
    for (int f = 1; f <= 300 && !b_burns; f++) {
        sfx_goto(&s, f);
        BurnStats st;
        b_burns = burn_stats(&s, b, &st) && st.ignited > 0;
    }
    CHECK(b_burns, "as brasas de um objeto acendem o vizinho");
    BurnFire* fires = NULL;
    int nf = burn_fire_sources(&s, &fires);
    CHECK(nf >= 1 && fires[0].count > 0 && fires[0].radius > 0.0f, "a frente vira fonte de fogo para a fumaça (%d pontos)",
          nf ? fires[0].count : 0);
    burn_fire_sources_free(fires, nf);
    scene_clear(&s);
    // an ignition object moving along x over a sheet lights a line
    scene_init_empty(&s);
    s.fps = 24.0f;
    int o = sfx_sheet(&s, 2.0f, 40, v3(0, 0, 0), v3(5, 5, 5));
    BurnSettings* bo = sfx_burn(&s, o, BURN_MODE_CHAR);
    bo->sources = BURN_SRC_OBJECT;
    bo->speed = 0.001f; // the torch lights; the front barely moves
    Object* e = scene_new_object(&s, OBJ_EMPTY, "Tocha", v3(-0.9f, 0, 0));
    int ei = (int)(e - s.objects);
    snprintf(bo->ignite_object, sizeof bo->ignite_object, "%s", s.objects[ei].name);
    bo->ignite_radius = 0.06f;
    for (int f = 1; f <= 24; f++) {
        s.objects[ei].loc.x = -0.9f + 1.8f * (float)(f - 1) / 23.0f;
        sfx_goto(&s, f);
    }
    BurnStats st;
    burn_stats(&s, o, &st);
    CHECK(st.ignited > 20 && st.ignited < 400, "a tocha acende uma linha por onde passa (%d vértices)", st.ignited);
    scene_clear(&s);
}

// A small fire domain on the CPU with a fire emitter beside a sheet: its flames light the sheet
static void test_burn_from_smoke(void) {
    printf("queimar: as chamas de um domínio de fogo acendem\n");
    smoke_sim_force_cpu(true);
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int sheet = sfx_sheet(&s, 0.6f, 24, v3(0, 0, 0.5f), v3(5, 5, 5));
    BurnSettings* bs = sfx_burn(&s, sheet, BURN_MODE_CHAR);
    bs->sources = BURN_SRC_FIRE;
    bs->fire_threshold = 0.05f;
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0.2f));
    s.objects[cube].scale = v3(0.15f, 0.15f, 0.15f);
    int sel[1] = { cube };
    int dom = smoke_quick_effect(&s, SMOKE_KIND_FIRE, sel, 1);
    if (dom >= 0) {
        VolumeData* v = object_volume(&s, &s.objects[dom]);
        v->smoke.max_resolution = 24;
        v->smoke.adaptive = false;
        v->revision++;
    }
    BurnStats st;
    bool lit = false;
    for (int f = 1; f <= 40 && !lit; f++) {
        sfx_goto(&s, f);
        lit = burn_stats(&s, sheet, &st) && st.ignited > 0;
    }
    CHECK(dom >= 0 && lit, "o fogo do domínio acende a folha acima dele");
    scene_clear(&s);
    smoke_sim_force_cpu(false);
}

static void test_wet_layer(void) {
    printf("camada molhada: seca com o tempo\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int o = sfx_sheet(&s, 1.0f, 10, v3(0, 0, 0), v3(0, 0, 0));
    Mesh* m = &s.meshes[s.objects[o].mesh];
    int k = wetlayer_add(&s, o);
    WetLayerSettings* w = &s.mods.items[k].wet;
    w->dry_time = 1.0f;
    float* src = mesh_attr_ensure(m, "wetness", MESH_ATTR_POINT, 1, false);
    for (uint32_t v = 0; v < m->vert_count; v++) src[v] = 1.0f;
    mesh_attr_changed(m, "wetness");
    sfx_goto(&s, 1);
    const float* wl = sfx_attr(&s, o, "wet_layer");
    float w1 = wl ? wl[0] : -1.0f;
    src = mesh_attr_ensure(m, "wetness", MESH_ATTR_POINT, 1, false); // the water is gone
    for (uint32_t v = 0; v < m->vert_count; v++) src[v] = 0.0f;
    mesh_attr_changed(m, "wetness");
    for (int f = 2; f <= 13; f++) sfx_goto(&s, f);
    wl = sfx_attr(&s, o, "wet_layer");
    float w13 = wl ? wl[0] : -1.0f;
    for (int f = 14; f <= 30; f++) sfx_goto(&s, f);
    wl = sfx_attr(&s, o, "wet_layer");
    float w30 = wl ? wl[0] : -1.0f;
    CHECK(fabsf(w1 - 1.0f) < 1e-3f && fabsf(w13 - 0.5f) < 0.03f && w30 < 1e-3f, "molhado 1, depois de meio segundo %.2f, seco %.3f",
          w13, w30);
    sfx_goto(&s, 13);
    wl = sfx_attr(&s, o, "wet_layer");
    CHECK(wl && fabsf(wl[0] - w13) < 0.01f, "voltar na linha do tempo mostra o quadro guardado");
    w->amount = 0.7f;
    sfx_goto(&s, 30);
    wl = sfx_attr(&s, o, "wet_layer");
    CHECK(wl && fabsf(wl[0] - 0.7f) < 1e-3f, "molhado em tudo");
    scene_clear(&s);
}

// The layered materials in the render: a white plane lit by a white World seen from above (CPU and GPU)
static void test_layers_render(void) {
    printf("camadas: queimado e molhado no render (CPU × GPU)\n");
    static Scene s;
    for (int kind = 0; kind < 2; kind++) {
        empty_scene(&s);
        s.render.world_color[0] = s.render.world_color[1] = s.render.world_color[2] = 1.0f;
        s.fps = 24.0f;
        int o = sfx_sheet(&s, 2.0f, 64, v3(0, 0, 0), v3(0, 0, 0));
        int mat = mat_new(&s, "base");
        NodeTree* t = s.materials[mat].tree;
        int p = nadd(t, NODE_BSDF_PRINCIPLED), out = nadd(t, NODE_OUTPUT_MATERIAL);
        nset(t, p, 0, 0.8f, 0.8f, 0.8f);
        nlink(t, p, 0, out, 0);
        object_set_material(&s.objects[o], mat);
        float c_center[3], c_ring[3], c_out[3];
        RenderCamera cam = cam_down(v3(0, 0, 3), 1.0f, 48, 48);
        if (kind == 0) { // consumed at the center, char around it, unburnt outside
            BurnSettings* b = sfx_burn(&s, o, BURN_MODE_CONSUME);
            b->speed = 0.4f;
            b->consume_delay = 0.6f;
            b->ember_width = 0.05f;
            b->edge_noise = 0.0f;
            b->remove_faces = false; // the material cuts it out
            for (int f = 1; f <= 24; f++) sfx_goto(&s, f);
            if (getenv("S4_DEBUG")) {
                const Mesh* em = object_eval_mesh(&s, &s.objects[o]);
                const float* ab = sfx_attr(&s, o, "burn");
                float mx = 0.0f;
                for (uint32_t v = 0; ab && v < em->vert_count; v++) mx = fmaxf(mx, ab[v]);
                printf("  (burn máx %.3f, %u vértices, %u faces)\n", mx, em->vert_count, em->face_count);
            }
        } else { // wet on x > 0
            Mesh* m = &s.meshes[s.objects[o].mesh];
            float* w = mesh_attr_ensure(m, "wetness", MESH_ATTR_POINT, 1, false);
            for (uint32_t v = 0; v < m->vert_count; v++) w[v] = m->co[v].x > 0.0f ? 1.0f : 0.0f;
            mesh_attr_changed(m, "wetness");
            int k = wetlayer_add(&s, o);
            s.mods.items[k].wet.dry_time = 0.0f;
            s.mods.items[k].wet.noise = 0.0f;
            sfx_goto(&s, 1);
        }
        CHECK(surface_layers_on(&s, o), "o objeto tem a camada (%s)", kind ? "molhado" : "queimado");
        for (int dev = 0; dev < 2; dev++) {
            float* img = dev ? gpu_image(&s, &cam, 32, NULL) : cpu_image(&s, &cam, 32);
            if (!img) continue;
            if (kind == 0) {
                region_mean(img, 48, 21, 21, 27, 27, c_center);
                region_mean(img, 48, 40, 21, 46, 27, c_out);
                // the ring between the hole and the outside: the darkest band along +x
                float darkest = 1e9f;
                for (int x = 26; x < 40; x++) {
                    float r[3];
                    region_mean(img, 48, x, 22, x + 1, 26, r);
                    darkest = fminf(darkest, (r[0] + r[1] + r[2]) / 3.0f);
                }
                float brightest = 0.0f;
                for (int i = 0; i < 48 * 48; i++) brightest = fmaxf(brightest, img[i * 3]);
                float cc = (c_center[0] + c_center[1] + c_center[2]) / 3.0f, co = (c_out[0] + c_out[1] + c_out[2]) / 3.0f;
                CHECK(cc > 0.9f && co > 0.5f && co < 0.95f && darkest < 0.5f * co && brightest > 1.5f,
                      "%s: furo mostra o mundo (%.2f), carvão escuro (%.2f), fora intacto (%.2f), brasa brilha (%.1f)", dev ? "GPU" : "CPU",
                      cc, darkest, co, brightest);
            } else {
                region_mean(img, 48, 4, 20, 14, 28, c_out);
                region_mean(img, 48, 34, 20, 44, 28, c_ring);
                float dry = (c_out[0] + c_out[1] + c_out[2]) / 3.0f, wet = (c_ring[0] + c_ring[1] + c_ring[2]) / 3.0f;
                CHECK(wet < dry * 0.85f && wet > 0.2f, "%s: o molhado escurece (%.3f seco, %.3f molhado)", dev ? "GPU" : "CPU", dry, wet);
            }
            free(img);
        }
        scene_clear(&s);
    }
}

static void test_layer_nodes(void) {
    printf("camadas: os nodes (compilam, energia)\n");
    static const int types[3] = { NODE_LAYER_WET, NODE_LAYER_BURN, NODE_BURN_INFO };
    for (int k = 0; k < 3; k++) {
        const NodeDef* d = node_def(types[k]);
        CHECK(d && d->idname && strncmp(d->idname, "TlShaderNode", 12) == 0, "node %d definido (%s)", types[k], d ? d->idname : "?");
    }
    NodeTree* t = calloc(1, sizeof *t);
    nodetree_init(t);
    int bi = nadd(t, NODE_BURN_INFO), p = nadd(t, NODE_BSDF_PRINCIPLED), bl = nadd(t, NODE_LAYER_BURN), wl = nadd(t, NODE_LAYER_WET);
    int out = nadd(t, NODE_OUTPUT_MATERIAL);
    nlink(t, p, 0, bl, 0);
    nlink(t, bi, 1, bl, 2);
    nlink(t, bl, 0, wl, 0);
    nlink(t, wl, 0, out, 0);
    SvmCompiled c;
    svm_compile_material(t, &c, true);
    CHECK(c.ok && c.surface_entry >= 0, "Informações de queima -> Queimado -> Camada molhada compila");
    svm_compiled_free(&c);
    free(t);
}

static void test_burn_file(void) {
    printf("queimar: .tlend v78\n");
    static Scene a, b;
    scene_init_empty(&a);
    int o = sfx_sheet(&a, 1.0f, 4, v3(0, 0, 0), v3(0, 0, 0));
    BurnSettings* bs = sfx_burn(&a, o, BURN_MODE_CONSUME);
    bs->speed = 0.0375f;
    bs->char_color[1] = 0.25f;
    snprintf(bs->ignite_object, sizeof bs->ignite_object, "Tocha");
    bs->sources = BURN_SRC_OBJECT | BURN_SRC_FIRE;
    int k = wetlayer_add(&a, o);
    snprintf(a.mods.items[k].wet.material, sizeof a.mods.items[k].wet.material, "Lama");
    a.mods.items[k].wet.dry_time = 12.5f;
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    const char* path = "tlender_test_burn.tlend";
    CHECK(scene_save_file(&a, &v, path, err, sizeof err), "salvar: %s", err);
    CHECK(scene_load_file(&b, NULL, path, err, sizeof err), "abrir: %s", err);
    int kb = mods_find(&b, o, MOD_BURN), kw = mods_find(&b, o, MOD_WET_LAYER);
    const BurnSettings* rb = kb >= 0 ? &b.mods.items[kb].burn : NULL;
    const WetLayerSettings* rw = kw >= 0 ? &b.mods.items[kw].wet : NULL;
    CHECK(rb && rb->mode == BURN_MODE_CONSUME && fabsf(rb->speed - 0.0375f) < 1e-6f && fabsf(rb->char_color[1] - 0.25f) < 1e-6f &&
              strcmp(rb->ignite_object, "Tocha") == 0 && rb->sources == (BURN_SRC_OBJECT | BURN_SRC_FIRE),
          "a queima volta igual");
    CHECK(rw && strcmp(rw->material, "Lama") == 0 && fabsf(rw->dry_time - 12.5f) < 1e-6f, "a camada molhada volta igual");
    scene_clear(&a);
    scene_clear(&b);
    remove(path);
}

static void test_burn_presets(void) {
    printf("queimar: predefinições e efeitos rápidos\n");
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    int paper = burn_preset_paper(&s, v3(0, 0, 0));
    int log = burn_preset_log(&s, v3(1, 0, 0));
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(-1, 0, 1));
    int k = burn_quick(&s, cube, BURN_MODE_CHAR);
    CHECK(paper >= 0 && log >= 0 && k >= 0 && burn_settings_of(&s, paper) && burn_settings_of(&s, paper)->mode == BURN_MODE_CONSUME,
          "papel, tronco e queimar rápido");
    int consumed = 0, burning_log = 0, cube_lit = 0;
    for (int f = 1; f <= 72; f++) sfx_goto(&s, f);
    BurnStats st;
    if (burn_stats(&s, paper, &st)) consumed = st.consumed;
    if (burn_stats(&s, log, &st)) burning_log = st.ignited;
    if (burn_stats(&s, cube, &st)) cube_lit = st.ignited;
    CHECK(consumed > 0 && burning_log > 0 && cube_lit > 0, "em 3 s o papel some em parte (%d), o tronco e o cubo queimam (%d, %d)", consumed,
          burning_log, cube_lit);
    scene_clear(&s);
}

// --- The terrain: no stretched columns, splashes ---

static void test_terrain_spikes(void) {
    printf("terreno: o que sobe não estica a superfície\n");
    for (int lim = 0; lim < 2; lim++) {
        GranularDomain* d = tg_flat(1.0f, 0.04f, GRAN_SAND);
        if (!d) return;
        GranularSettings gs = d->gs;
        gs.spike_limit = lim ? 0.2f : 0.0f;
        gs.settle_speed = 0.0f;
        gd_set_settings(d, &gs);
        // a thin column of grains standing 1 m tall on the ground (held for one frame: what clings to a rising body)
        gd_spawn_cylinder(d, 0.0f, 0.0f, 0.05f, 0.0f, 1.0f);
        double v0 = gd_total_volume(d);
        gd_step_frame(d, 1.0f / 24.0f, NULL);
        float top = gd_height_at(d, 0.0f, 0.0f);
        double v1 = gd_total_volume(d);
        if (lim) {
            CHECK(top < 0.3f, "com o limite: a superfície fica baixa (%.2f m), o resto são grãos", top);
            CHECK(fabs(v1 - v0) < 0.01 * v0, "volume mantido (%.5f -> %.5f)", v0, v1);
            const float* g;
            int ng = gd_grains(d, &g);
            int high = 0;
            for (int i = 0; i < ng; i++) high += g[i * 4 + 2] > 0.4f;
            CHECK(high > 50, "os grãos de cima aparecem soltos (%d acima de 40 cm)", high);
        } else {
            CHECK(top > 0.5f, "sem limite a coluna estica a superfície (%.2f m)", top);
        }
        gd_free(d);
    }
}

static void test_terrain_splash(void) {
    printf("terreno: respingos que caem de volta\n");
    GranularDomain* d = tg_flat(2.0f, 0.02f, GRAN_SNOW);
    if (!d) return;
    GranularSettings gs = d->gs;
    gs.mode = GRAN_MODE_TRAILS;
    gs.compaction = 0.0f;
    gs.elasticity = 0.0f;
    gs.splash = 0.8f;
    gd_set_settings(d, &gs);
    double v0 = gd_total_volume(d);
    vec3* pos;
    uint32_t* tris;
    int nt = tg_sphere(v3(0, 0, 0), 0.12f, 32, 16, &pos, &tris);
    GranularCollider c;
    memset(&c, 0, sizeof c);
    granular_collider_build(&c, pos, NULL, 2 + 15 * 32, tris, nt, 0.01f, 3);
    c.friction = 0.5f;
    // a ball falling at 4 m/s into the snow: 17 cm in one frame
    float z0 = 0.12f, z1 = z0 - 4.0f / 24.0f;
    c.world0 = mat4_translate(v3(0, 0, z0));
    c.world1 = mat4_translate(v3(0, 0, z1));
    const GranularCollider* cs[1] = { &c };
    gd_set_colliders(d, cs, 1);
    gd_step_frame(d, 1.0f / 24.0f, NULL);
    int flying = d->sp_count;
    float zmax = 0.0f;
    for (int k = 0; k < d->sp_count; k++) zmax = fmaxf(zmax, d->sp[k * 8 + 2]);
    c.world0 = c.world1;
    for (int f = 0; f < 72; f++) gd_step_frame(d, 1.0f / 24.0f, NULL);
    double v1 = gd_total_volume(d);
    int left = d->sp_count;
    float outside = 0.0f; // the snow landed around the hole: higher than the rest beyond the rim
    for (float r = 0.2f; r < 0.6f; r += 0.02f) outside = fmaxf(outside, gd_height_at(d, r, 0.0f));
    CHECK(flying > 20, "o impacto joga neve para cima (%d pedaços)", flying);
    CHECK(left == 0, "todos caem de volta (%d no ar depois de 3 s)", left);
    CHECK(fabs(v1 - v0) < 0.02 * fabs(v0), "volume mantido (%.5f -> %.5f)", v0, v1);
    CHECK(outside > 0.002f, "o que caiu fica em volta do buraco (%.3f m)", outside);
    (void)zmax;
    // slow: nothing splashes
    gd_reset(d);
    c.world0 = mat4_translate(v3(0.5f, 0.5f, 0.12f));
    c.world1 = mat4_translate(v3(0.5f, 0.5f, 0.10f));
    gd_set_colliders(d, cs, 1);
    gd_step_frame(d, 1.0f / 24.0f, NULL);
    CHECK(d->sp_count == 0, "devagar não respinga (%d)", d->sp_count);
    granular_collider_free(&c);
    free(pos);
    free(tris);
    gd_free(d);
}

static void test_surface_fx_all(void) {
    test_burn_front();
    test_burn_upward_wet_fuel();
    test_burn_modes();
    test_burn_sources();
    test_burn_from_smoke();
    test_wet_layer();
    test_layer_nodes();
    test_burn_file();
    test_burn_presets();
    test_terrain_spikes();
    test_terrain_splash();
}

// burn-scene <file>: a sheet of paper and a log burning in a fire domain, a cube getting wet under a little liquid... the
// demo of the UI test
static int burn_scene(const char* path) {
    static Scene s;
    scene_init_empty(&s);
    s.fps = 24.0f;
    s.frame_end = 120;
    int paper = burn_preset_paper(&s, v3(-0.3f, 0, 0));
    int log = burn_preset_log(&s, v3(0.5f, 0, 0));
    int sel[1] = { paper };
    smoke_quick_effect(&s, SMOKE_KIND_FIRE, sel, 1);
    s.objects[paper].smoke.emit = false;
    int sel2[1] = { log };
    smoke_quick_effect(&s, SMOKE_KIND_FIRE, sel2, 1);
    s.objects[log].smoke.emit = false;
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(-1.2f, 0, 0.3f));
    s.objects[cube].scale = v3(0.3f, 0.3f, 0.3f);
    int k = wetlayer_add(&s, cube);
    if (k >= 0) s.mods.items[k].wet.amount = 0.6f;
    add_camera(&s, v3(0.0f, -3.0f, 1.0f), v3(TL_DEG2RAD(78.0f), 0.0f, 0.0f), 35.0f);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(&s, &v, path, err, sizeof err);
    printf("%s: %s\n", path, ok ? "gravado" : err);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// bench-burn [side]: a side x side quads sheet burning from its center (the stage per frame: the front, the
// attributes, the consume mode's faces and curl), and the terrain's spike limit on a 10 x 10 m terrain awake
static int bench_burn(int side) {
    static Scene s;
    for (int mode = 0; mode < 2; mode++) {
        scene_init_empty(&s);
        s.fps = 24.0f;
        int o = sfx_sheet(&s, 10.0f, side, v3(0, 0, 0), v3(0, 0, 0));
        BurnSettings* b = sfx_burn(&s, o, mode);
        b->speed = 0.5f;
        b->noise = 0.5f;
        double t0 = tl_time_seconds(), worst = 0.0;
        for (int f = 1; f <= 48; f++) {
            double a = tl_time_seconds();
            sfx_goto(&s, f);
            worst = fmax(worst, tl_time_seconds() - a);
        }
        double total = tl_time_seconds() - t0;
        BurnStats st;
        burn_stats(&s, o, &st);
        printf("%s: %d vértices, 48 quadros: %.2f ms/quadro (pior %.2f ms; a etapa %.2f ms no último), %d acesos, %d consumidos\n",
               mode ? "consumir" : "carbonizar", st.verts, total * 1e3 / 48.0, worst * 1e3, st.ms, st.ignited, st.consumed);
        // a jump back and forth: the earlier frames are thresholds of the same state
        double tj = tl_time_seconds();
        sfx_goto(&s, 10);
        sfx_goto(&s, 48);
        printf("  voltar ao quadro 10 e ir ao 48: %.2f ms\n", (tl_time_seconds() - tj) * 1e3);
        scene_clear(&s);
    }
    for (int lim = 0; lim < 2; lim++) { // the frame of an awake terrain with and without the spike limit (CPU)
        GranularDomain* d = tg_flat(4.0f, 0.04f, GRAN_SAND);
        if (!d) break;
        GranularSettings gs = d->gs;
        gs.spike_limit = lim ? 0.2f : 0.0f;
        gs.settle_speed = 0.0f;
        gd_set_settings(d, &gs);
        gd_wake_box(d, v3(-1, -1, -1), v3(1, 1, 1));
        double best = 1e9;
        for (int k = 0; k < 4; k++) {
            double t = tl_time_seconds();
            gd_step_frame(d, 1.0f / 24.0f, NULL);
            best = fmin(best, tl_time_seconds() - t);
        }
        printf("terreno 4 x 4 m, 2 x 2 m acordado (CPU), %s limite de picos: %.1f ms/quadro\n", lim ? "com" : "sem", best * 1e3);
        gd_free(d);
    }
    return 0;
}

static int test_surface_fx_main(int argc, char** argv) {
    if (strcmp(argv[1], "bench-burn") == 0) return bench_burn(argc > 2 ? atoi(argv[2]) : 500);
    if (strcmp(argv[1], "burn-scene") == 0) {
        if (argc < 3) {
            printf("uso: burn-scene <arquivo>\n");
            return 1;
        }
        return burn_scene(argv[2]);
    }
    test_surface_fx_all();
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    test_layers_render();
    if (g_gpu_ok) {
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

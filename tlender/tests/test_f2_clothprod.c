// Production cloth (plan item S20): tearing along a curve, cutting at a frame, internal springs. `tlender_tests
// clothprod`. (The reference scene of S20 in the health panel is bench-cloth, in test_cloth.c.)

// A grid of n x n vertices (size m, centered, in the XY plane) as a bare mesh.
static void cp_grid(Mesh* m, int n, float size) {
    mesh_reset(m);
    for (int j = 0; j < n; j++)
        for (int i = 0; i < n; i++) mesh_add_vert(m, v3(size * ((float)i / (n - 1) - 0.5f), size * ((float)j / (n - 1) - 0.5f), 0.0f));
    for (int j = 0; j + 1 < n; j++)
        for (int i = 0; i + 1 < n; i++) {
            uint32_t a = (uint32_t)(j * n + i), q[4] = { a, a + 1, a + (uint32_t)n + 1, a + (uint32_t)n };
            mesh_add_face(m, q, 4);
        }
    mesh_rebuild(m);
}

// The pieces a mesh's faces fall into (joined through shared vertices).
static int cp_pieces(const Mesh* m) {
    uint32_t n = m->vert_count;
    uint32_t* parent = malloc(sizeof *parent * (n ? n : 1));
    for (uint32_t i = 0; i < n; i++) parent[i] = i;
    for (uint32_t f = 0; f < m->face_count; f++)
        for (uint32_t k = 1; k < m->face_size[f]; k++) {
            uint32_t a = m->loops[m->face_start[f]], b = m->loops[m->face_start[f] + k];
            while (parent[a] != a) a = parent[a];
            while (parent[b] != b) b = parent[b];
            if (a != b) parent[a > b ? a : b] = a > b ? b : a;
        }
    uint8_t* used = calloc(n ? n : 1, 1);
    for (uint32_t l = 0; l < m->loop_count; l++) used[m->loops[l]] = 1;
    int pieces = 0;
    for (uint32_t i = 0; i < n; i++)
        if (used[i] && parent[i] == i) pieces++;
    free(parent), free(used);
    return pieces;
}

static void test_clothprod_split(void) {
    printf("-- tecido de produção: a malha dividida no caminho do rasgo\n");
    Mesh m;
    memset(&m, 0, sizeof m);
    const int n = 11;
    cp_grid(&m, n, 2.0f);
    int g = mesh_vgroup_add(&m, "pino");
    for (uint32_t v = 0; v < m.vert_count; v++) mesh_set_weight(&m, g, v, m.co[v].y > 0.99f ? 1.0f : 0.0f);
    // a line across the whole cloth at x = 0, given as a polyline a little off the vertices
    vec3 line[3] = { v3(0.02f, -1.2f, 0.1f), v3(-0.03f, 0.0f, 0.1f), v3(0.01f, 1.2f, 0.1f) };
    uint32_t(*edges)[2] = NULL;
    int ne = cloth_tear_path_polyline(&m, m.co, line, 3, &edges);
    bool on_line = ne > 0;
    for (int e = 0; e < ne; e++) on_line = on_line && fabsf(m.co[edges[e][0]].x) < 1e-5f && fabsf(m.co[edges[e][1]].x) < 1e-5f;
    CHECK(ne == n - 1 && on_line, "caminho pela curva: %d arestas, todas na coluna do meio", ne);
    ClothTear t;
    bool ok = cloth_tear_split(&m, (const uint32_t(*)[2])edges, ne, &t);
    CHECK(ok && t.weld_count == n && (int)t.split.vert_count == n * n + n && t.split.face_count == m.face_count,
          "divisão: %d soldas (uma por vértice do caminho), %u vértices, as mesmas faces", ok ? t.weld_count : 0, ok ? t.split.vert_count : 0);
    if (ok) {
        bool same = true, weights = true;
        for (int w = 0; w < t.weld_count; w++) {
            uint32_t a = t.weld[w][0], b = t.weld[w][1];
            same = same && v3_len(v3_sub(t.split.co[a], t.split.co[b])) < 1e-7f && t.src[a] == t.src[b] && t.src[b] < m.vert_count;
            weights = weights && t.split.vgroups[g].w[a] == t.split.vgroups[g].w[b];
        }
        CHECK(same && weights, "os dois lados de cada solda nascem no mesmo lugar, com os mesmos pesos");
        CHECK(cp_pieces(&t.split) == 2, "sem as soldas o pano são 2 pedaços (%d)", cp_pieces(&t.split));
        // what is shown: nothing broken = the input again; all broken = the two pieces
        Mesh out;
        memset(&out, 0, sizeof out);
        uint32_t* map = malloc(sizeof *map * t.split.vert_count);
        uint8_t* broken = calloc((size_t)t.weld_count, 1);
        ok = cloth_tear_output(&t, t.split.co, broken, &out, map);
        bool back = ok && out.vert_count == m.vert_count && out.face_count == m.face_count && cp_pieces(&out) == 1;
        for (uint32_t i = 0; back && i < t.split.vert_count; i++) back = v3_len(v3_sub(out.co[map[i]], t.split.co[i])) < 1e-6f;
        CHECK(back, "mostrado sem nada rasgado: a malha de entrada (%u vértices, 1 pedaço)", ok ? out.vert_count : 0);
        for (int w = 0; w < 4; w++) broken[w] = 1; // the first four places open
        ok = cloth_tear_output(&t, t.split.co, broken, &out, map);
        CHECK(ok && out.vert_count == m.vert_count + 4 && cp_pieces(&out) == 1, "4 soldas abertas: 4 vértices a mais, ainda 1 pedaço (%u)",
              ok ? out.vert_count : 0);
        memset(broken, 1, (size_t)t.weld_count);
        ok = cloth_tear_output(&t, t.split.co, broken, &out, map);
        CHECK(ok && out.vert_count == t.split.vert_count && cp_pieces(&out) == 2, "todas abertas: os 2 pedaços");
        // the gap: only the welds pulled further apart than it break, and they stay broken
        vec3* pos = malloc(sizeof *pos * t.split.vert_count);
        memcpy(pos, t.split.co, sizeof *pos * t.split.vert_count);
        memset(broken, 0, (size_t)t.weld_count);
        pos[t.weld[2][1]].x += 0.05f;
        pos[t.weld[5][1]].x += 0.005f;
        int nb = cloth_tear_update(&t, pos, 0.02f, broken);
        memcpy(pos, t.split.co, sizeof *pos * t.split.vert_count);
        int nb2 = cloth_tear_update(&t, pos, 0.02f, broken);
        CHECK(nb == 1 && broken[2] && !broken[5] && nb2 == 0 && broken[2], "abertura: só a solda puxada além de 2 cm quebra, e continua quebrada");
        free(pos), free(map), free(broken);
        mesh_free(&out);
        cloth_tear_free(&t);
    }
    free(edges);
    // a path that ends inside the cloth: its inner end is not split
    vec3 half[2] = { v3(0.0f, -1.2f, 0.0f), v3(0.0f, 0.0f, 0.0f) };
    ne = cloth_tear_path_polyline(&m, m.co, half, 2, &edges);
    ok = cloth_tear_split(&m, (const uint32_t(*)[2])edges, ne, &t);
    CHECK(ok && ne == 5 && t.weld_count == 5 && cp_pieces(&t.split) == 1, "caminho que termina no meio: %d arestas, %d soldas (a ponta de dentro fica inteira), 1 pedaço",
          ne, ok ? t.weld_count : 0);
    if (ok) cloth_tear_free(&t);
    free(edges);
    // by a vertex group
    int gt = mesh_vgroup_add(&m, "rasgo");
    for (uint32_t v = 0; v < m.vert_count; v++) mesh_set_weight(&m, gt, v, fabsf(m.co[v].y) < 1e-5f ? 1.0f : 0.0f);
    ne = cloth_tear_path_group(&m, m.vgroups[gt].w, &edges);
    CHECK(ne == n - 1, "caminho pelo grupo de vértices: %d arestas na linha do meio", ne);
    free(edges);
    mesh_free(&m);
}

// The solver's sewing springs on and off.
static void test_clothprod_sew(void) {
    printf("-- tecido de produção: soldas ligadas e desligadas no solver\n");
    // two separate triangles side by side, one vertex of each sewn to the other's
    vec3 rest[6] = { v3(0, 0, 0), v3(1, 0, 0), v3(0, 1, 0), v3(1.2f, 0, 0), v3(2.2f, 0, 0), v3(1.2f, 1, 0) };
    uint32_t tris[2][3] = { { 0, 1, 2 }, { 3, 4, 5 } };
    float mass[6] = { 0.1f, 0.1f, 0.1f, 0.1f, 0.1f, 0.1f };
    float pin[6] = { 1, 0, 1, 0, 1, 1 };
    uint32_t sew[1][2] = { { 1, 3 } };
    ClothSettings cs;
    cloth_settings_defaults(&cs);
    cs.use_sewing_springs = true;
    ClothSimDesc d;
    memset(&d, 0, sizeof d);
    d.vert_count = 6, d.rest = rest, d.tri_count = 2, d.tris = (const uint32_t(*)[3])tris, d.mass = mass, d.pin = pin;
    d.sew = (const uint32_t(*)[2])sew, d.sew_count = 1;
    d.mat = cloth_material_from_settings(&cs, 1.0f);
    float gap[2];
    for (int off = 0; off < 2; off++) {
        ClothSim* sim = cloth_sim_create(&d);
        if (off) cloth_sim_sew_enable(sim, 0, false);
        ClothStepInput in;
        memset(&in, 0, sizeof in);
        in.dt = 1.0f / 24.0f, in.substeps = 5, in.iterations = 6;
        for (int f = 0; f < 20; f++) cloth_sim_step(sim, &in, NULL);
        const vec3* x = cloth_sim_positions(sim);
        gap[off] = v3_len(v3_sub(x[1], x[3]));
        if (!off) CHECK(cloth_sim_sew_count(sim) == 1 && cloth_sim_sew_enabled(sim, 0), "uma solda, ligada");
        else CHECK(!cloth_sim_sew_enabled(sim, 0), "solda desligada");
        cloth_sim_free(sim);
    }
    CHECK(gap[0] < 0.12f && gap[1] > 0.19f, "ligada, a solda fecha os 20 cm (%.3f m); desligada, não puxa (%.3f m)", gap[0], gap[1]);
}

// A cloth of n x n held by its two sides (x = -1 and x = +1), with the path's curve across the middle. The object's
// scale along x is keyed: the sides are pulled apart and the cloth tears along the curve.
typedef struct CpScene {
    Scene s;
    int cloth, curve, mod, nv;
} CpScene;

static void cp_scene(CpScene* c, int n, bool gpu) {
    scene_init_empty(&c->s);
    c->s.frame_start = 1, c->s.frame_end = 40;
    c->s.use_gravity = true;
    c->cloth = scene_add_primitive(&c->s, PRIM_PLANE, v3(0, 0, 1.0f));
    cloth_scene_grid(&c->s, c->cloth, n, 2.0f);
    Mesh* m = &c->s.meshes[c->s.objects[c->cloth].mesh];
    c->nv = n * n;
    int g = mesh_vgroup_add(m, "lados");
    for (uint32_t v = 0; v < m->vert_count; v++) mesh_set_weight(m, g, v, fabsf(m->co[v].x) > 0.99f ? 1.0f : 0.0f);
    mesh_weights_changed(m);
    // the curve: a line of loose edges over the cloth at x = 0, a little above it
    int mi = scene_alloc_mesh(&c->s);
    Mesh* cm = &c->s.meshes[mi];
    for (int k = 0; k <= 8; k++) mesh_add_vert(cm, v3(0.0f, -1.3f + 2.6f * (float)k / 8.0f, 0.0f));
    for (uint32_t k = 0; k < 8; k++) mesh_add_loose_edge(cm, k, k + 1);
    mesh_rebuild(cm);
    cm->refcount = 1;
    Object* co = scene_new_object(&c->s, OBJ_MESH, "Curva do rasgo", v3(0, 0, 1.2f));
    co->mesh = mi;
    c->curve = (int)(co - c->s.objects);
    c->mod = mods_add(&c->s, c->cloth, MOD_CLOTH);
    ClothSettings* cs = &c->s.mods.items[c->mod].cloth;
    cs->frame_end = 40;
    cs->use_gpu = gpu;
    snprintf(cs->vertex_group_mass, sizeof cs->vertex_group_mass, "lados");
    snprintf(cs->tear_curve, sizeof cs->tear_curve, "Curva do rasgo");
    scene_update_world(&c->s);
}

static void test_clothprod_tear(bool gpu) {
    printf("-- tecido de produção: rasgo pela curva quando os lados são puxados (%s)\n", gpu ? "GPU" : "CPU");
    static CpScene c;
    const int n = 21;
    cp_scene(&c, n, gpu);
    Scene* s = &c.s;
    s->mods.items[c.mod].cloth.tear_gap = 0.02f;
    // the sides pulled apart: scale x 1 at frame 6, 1.5 at frame 30
    s->frame_current = 6;
    s->objects[c.cloth].scale = v3(1, 1, 1);
    anim_key_object(s, c.cloth, 6.0f, KEY_SCALE, 0, 0);
    s->objects[c.cloth].scale = v3(1.5f, 1, 1);
    anim_key_object(s, c.cloth, 30.0f, KEY_SCALE, 0, 0);
    ClothInfo info;
    int torn5 = -1, welds = 0, verts5 = 0, first_torn = -1;
    for (int f = 1; f <= 34; f++) {
        cloth_scene_frame(s, f);
        cloth_info(s, c.mod, &info);
        if (f == 5) {
            torn5 = info.tear_torn, welds = info.tear_welds;
            verts5 = (int)object_eval_mesh(s, &s->objects[c.cloth])->vert_count;
        }
        if (first_torn < 0 && info.tear_torn > 0) first_torn = f;
    }
    const Mesh* em = object_eval_mesh(s, &s->objects[c.cloth]);
    cloth_info(s, c.mod, &info);
    printf("  %d soldas no caminho; a primeira abre no quadro %d; no quadro 34: %d abertas, malha mostrada com %u vértices (era %d), %d pedaço(s); passo %.2f ms%s\n",
           welds, first_torn, info.tear_torn, em->vert_count, verts5, cp_pieces(em), info.ms_step, info.gpu ? " (GPU)" : "");
    CHECK(welds == n && torn5 == 0 && verts5 == c.nv, "antes de puxar: %d soldas inteiras, a malha mostrada é a de entrada (%d vértices)", welds, verts5);
    CHECK(first_torn > 6 && info.tear_torn == welds, "puxado, o pano rasga pela curva inteira (%d de %d soldas abertas, a primeira no quadro %d)",
          info.tear_torn, welds, first_torn);
    CHECK((int)em->vert_count == c.nv + welds && cp_pieces(em) == 2, "a malha mostrada ganhou os %d vértices do rasgo e são 2 pedaços", welds);
    // the two pieces are apart at the path: a gap along x between the vertices that were the same
    mat4 w = object_matrix(&s->objects[c.cloth]);
    float lmax = -1e9f, rmin = 1e9f;
    for (uint32_t v = 0; v < em->vert_count; v++) {
        vec3 p = mat4_mul_point(w, em->co[v]);
        if (p.x < 0.0f) lmax = fmaxf(lmax, p.x);
        else rmin = fminf(rmin, p.x);
    }
    CHECK(rmin - lmax > 0.05f, "há um vão entre as duas metades (%.3f m)", rmin - lmax);
    // back to a cached frame before the tear: whole again; forward: torn again (the welds' state goes with the frames)
    cloth_scene_frame(s, 5);
    int back_verts = (int)object_eval_mesh(s, &s->objects[c.cloth])->vert_count;
    cloth_scene_frame(s, 34);
    int fwd_verts = (int)object_eval_mesh(s, &s->objects[c.cloth])->vert_count;
    CHECK(back_verts == c.nv && fwd_verts == c.nv + welds, "voltar a um quadro do cache mostra o pano inteiro; avançar, o rasgo (%d e %d vértices)",
          back_verts, fwd_verts);
    scene_clear(s);
}

static void test_clothprod_cut(void) {
    printf("-- tecido de produção: corte pela curva num quadro\n");
    static CpScene c;
    const int n = 17;
    cp_scene(&c, n, false);
    Scene* s = &c.s;
    ClothSettings* cs = &s->mods.items[c.mod].cloth;
    cs->tear_gap = 0.0f; // no tearing by force: only the cut
    cs->cut_frame = 12;
    ClothInfo info;
    int torn11 = -1, torn12 = -1;
    float zmid11 = 0.0f, zmid30 = 0.0f;
    for (int f = 1; f <= 30; f++) {
        cloth_scene_frame(s, f);
        cloth_info(s, c.mod, &info);
        const Mesh* em = object_eval_mesh(s, &s->objects[c.cloth]);
        float zmin = 1e9f;
        for (uint32_t v = 0; v < em->vert_count; v++) zmin = fminf(zmin, em->co[v].z);
        if (f == 11) torn11 = info.tear_torn, zmid11 = zmin;
        if (f == 12) torn12 = info.tear_torn;
        if (f == 30) zmid30 = zmin;
    }
    const Mesh* em = object_eval_mesh(s, &s->objects[c.cloth]);
    printf("  soldas abertas: %d no quadro 11, %d no 12; o ponto mais baixo do pano vai de %.3f m (quadro 11) para %.3f m (quadro 30)\n", torn11, torn12, zmid11,
           zmid30);
    CHECK(torn11 == 0 && torn12 == info.tear_welds && info.tear_welds == n, "o caminho inteiro é cortado no quadro 12 (%d de %d)", torn12,
          info.tear_welds);
    CHECK(cp_pieces(em) == 2 && zmid30 < zmid11 - 0.5f, "cortado, as duas metades caem penduradas pelos lados (o ponto mais baixo desceu %.3f m)",
          zmid11 - zmid30);
    // the settings by name (the .tlend's modifier parameters)
    char buf[8192];
    cloth_settings_params(cs, buf, sizeof buf);
    ClothSettings r;
    cloth_settings_defaults(&r);
    bool parsed = true;
    char* tok = buf;
    while (tok && *tok) {
        char* semi = strchr(tok, ';');
        if (semi) *semi = 0;
        char* eq = strchr(tok, '=');
        if (eq) {
            *eq = 0;
            if (!strcmp(tok, "tear_curve") || !strcmp(tok, "cut_frame") || !strcmp(tok, "tear_gap") || !strcmp(tok, "use_internal_springs"))
                parsed = cloth_settings_set_param(&r, tok, eq + 1) && parsed;
        }
        tok = semi ? semi + 1 : NULL;
    }
    CHECK(parsed && !strcmp(r.tear_curve, "Curva do rasgo") && r.cut_frame == 12 && r.tear_gap == 0.0f, "os ajustes do rasgo vão e voltam pelos parâmetros do modificador");
    scene_clear(s);
}

// Internal springs: a closed sphere of cloth falls on a floor; with them it keeps its height.
static float cp_ball_height(bool internal, int* springs) {
    static Scene s;
    scene_init_empty(&s);
    s.frame_start = 1, s.frame_end = 60;
    s.use_gravity = true;
    int floor = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[floor].scale = v3(4, 4, 1);
    phys_collision_defaults(&s.objects[floor].collision);
    s.objects[floor].collision.use = true;
    int ball = scene_add_uv_sphere(&s, 24, 12, 0.5f, v3(0, 0, 0.6f));
    int mi = mods_add(&s, ball, MOD_CLOTH);
    ClothSettings* cs = &s.mods.items[mi].cloth;
    cs->frame_end = 60;
    cs->use_gpu = false;
    cs->use_internal_springs = internal;
    cs->internal_tension_stiffness = 15.0f;
    scene_update_world(&s);
    for (int f = 1; f <= 50; f++) cloth_scene_frame(&s, f);
    ClothInfo info;
    cloth_info(&s, mi, &info);
    if (springs) *springs = info.internal_springs;
    const Mesh* em = object_eval_mesh(&s, &s.objects[ball]);
    mat4 w = object_matrix(&s.objects[ball]);
    float zmin = 1e9f, zmax = -1e9f;
    for (uint32_t v = 0; v < em->vert_count; v++) {
        float z = mat4_mul_point(w, em->co[v]).z;
        zmin = fminf(zmin, z), zmax = fmaxf(zmax, z);
    }
    scene_clear(&s);
    return zmax - zmin;
}

static void test_clothprod_internal(void) {
    printf("-- tecido de produção: molas internas\n");
    // the pairs across a sphere
    static Scene s;
    scene_init_empty(&s);
    int ball = scene_add_uv_sphere(&s, 24, 12, 0.5f, v3(0, 0, 0));
    const Mesh* m = &s.meshes[s.objects[ball].mesh];
    uint32_t(*pairs)[2] = NULL;
    int np = cloth_internal_springs(m, m->co, 0.0f, 0.7853982f, 1, &pairs);
    bool across = np > 0;
    float lmin = 1e9f;
    for (int k = 0; k < np; k++) {
        float l = v3_len(v3_sub(m->co[pairs[k][0]], m->co[pairs[k][1]]));
        lmin = fminf(lmin, l);
        across = across && pairs[k][0] != pairs[k][1];
    }
    CHECK(across && np >= (int)m->vert_count / 3 && lmin > 0.6f, "esfera: %d molas de um lado ao outro (a mais curta %.2f m; diâmetro 1 m)", np, lmin);
    free(pairs);
    np = cloth_internal_springs(m, m->co, 0.3f, 0.7853982f, 1, &pairs);
    CHECK(np == 0, "comprimento máximo menor que a esfera: nenhuma mola");
    free(pairs);
    Mesh plane;
    memset(&plane, 0, sizeof plane);
    cp_grid(&plane, 9, 2.0f);
    np = cloth_internal_springs(&plane, plane.co, 0.0f, 0.7853982f, 1, &pairs);
    CHECK(np == 0, "pano aberto (um plano): nenhuma mola interna");
    free(pairs);
    mesh_free(&plane);
    scene_clear(&s);
    int ns = 0;
    float flat = cp_ball_height(false, NULL), full = cp_ball_height(true, &ns);
    printf("  bola de pano de 1 m caída no chão, quadro 50: altura %.3f m sem molas internas, %.3f m com (%d molas)\n", flat, full, ns);
    CHECK(ns > 0 && full > flat + 0.05f && full > 0.92f, "com as molas internas a bola mantém a altura (%.3f m contra %.3f m)", full, flat);
}

static void test_f2_clothprod_all(void) {
    printf("\n== Tecido de produção (S20) ==\n");
    test_clothprod_split();
    test_clothprod_sew();
    test_clothprod_tear(false);
    if (cloth_gpu_available()) test_clothprod_tear(true);
    else printf("  (sem GPU para o tecido: o rasgo na GPU fica de fora)\n");
    test_clothprod_cut();
    test_clothprod_internal();
}

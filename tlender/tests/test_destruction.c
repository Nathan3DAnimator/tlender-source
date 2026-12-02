// Destruction and foliage (fracture.h, destruction.h, foliage.h): Voronoi fracture, glue, damage, plants.
#include "../src/fracture.h"

// Every directed edge has its twin once: a closed, consistently oriented piece (hash of the pairs).
static bool frac_closed(const Mesh* m, int* bad_out) {
    uint64_t* keys = malloc(sizeof *keys * (m->loop_count ? m->loop_count : 1));
    if (!keys) return false;
    uint32_t n = 0;
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) keys[n++] = (uint64_t)m->loops[s + i] << 32 | m->loops[s + (i + 1) % k];
    }
    // sort and look each reverse up
    for (uint32_t gap = n / 2; gap > 0; gap /= 2) // shell sort (no qsort comparator for uint64 in C89 style)
        for (uint32_t i = gap; i < n; i++) {
            uint64_t t = keys[i];
            uint32_t j = i;
            while (j >= gap && keys[j - gap] > t) {
                keys[j] = keys[j - gap];
                j -= gap;
            }
            keys[j] = t;
        }
    int bad = 0;
    for (uint32_t i = 0; i < n; i++) {
        if (i + 1 < n && keys[i + 1] == keys[i]) bad++; // duplicate directed edge
        uint64_t r = keys[i] << 32 | keys[i] >> 32;
        uint32_t lo = 0, hi = n;
        while (lo < hi) {
            uint32_t md = (lo + hi) / 2;
            if (keys[md] < r) lo = md + 1;
            else hi = md;
        }
        if (lo >= n || keys[lo] != r) bad++;
    }
    free(keys);
    if (bad_out) *bad_out = bad;
    return bad == 0;
}

static void frac_mesh_of(Mesh* out, PrimitiveType t) {
    memset(out, 0, sizeof *out);
    mesh_build_primitive(out, t);
}

typedef struct FracCheck {
    double vol_sum;
    int open_pieces;
    int bad_edges;
    int interior_faces;
    int pieces;
} FracCheck;

static void frac_check(const FractureResult* r, FracCheck* c) {
    memset(c, 0, sizeof *c);
    c->pieces = r->count;
    for (int i = 0; i < r->count; i++) {
        const Mesh* m = &r->pieces[i].mesh;
        c->vol_sum += fracture_mesh_volume(m, NULL);
        int bad = 0;
        if (!frac_closed(m, &bad)) {
            c->open_pieces++;
            c->bad_edges += bad;
        }
        for (uint32_t f = 0; f < m->face_count; f++) c->interior_faces += m->face_mat[f] == r->interior_slot;
    }
}

static void test_fracture_basic(void) {
    printf("-- destruição: fratura de Voronoi\n");
    Mesh cube;
    frac_mesh_of(&cube, PRIM_CUBE);
    double v0 = fracture_mesh_volume(&cube, NULL);
    CHECK(fabs(v0 - 8.0) < 1e-5, "volume do cubo 8 (%g)", v0);
    FractureSettings fs;
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_PLAIN);
    fs.count = 20;
    fs.margin = 0.0f;
    FractureResult r;
    char err[128];
    bool ok = fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
    CHECK(ok && r.count >= 15, "cubo em ~20 peças (%d) %s", r.count, err);
    FracCheck c;
    frac_check(&r, &c);
    CHECK(fabs(c.vol_sum - 8.0) < 1e-4, "volume conservado: %.6f", c.vol_sum);
    CHECK(c.open_pieces == 0, "peças fechadas (%d abertas, %d arestas)", c.open_pieces, c.bad_edges);
    CHECK(c.interior_faces > 0 && r.interior_slot == 1, "faces internas no slot Interior (%d, slot %d)", c.interior_faces,
          r.interior_slot);
    CHECK(r.contact_count >= r.count - 1, "contatos de cola (%d para %d peças)", r.contact_count, r.count);
    double asum = 0.0;
    for (int i = 0; i < r.contact_count; i++) asum += r.contacts[i].area;
    CHECK(asum > 1.0, "área de contato total %g", asum);
    fracture_result_free(&r);

    // with noise on the interior faces and edges (stone): still closed, volume close
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_STONE);
    fs.count = 30;
    fs.margin = 0.0f;
    ok = fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
    frac_check(&r, &c);
    CHECK(ok && r.count >= 20, "pedra: %d peças", r.count);
    CHECK(c.open_pieces == 0, "pedra: peças fechadas (%d abertas, %d arestas)", c.open_pieces, c.bad_edges);
    CHECK(fabs(c.vol_sum - 8.0) < 0.08, "pedra: volume ~ conservado (%.4f)", c.vol_sum);
    fracture_result_free(&r);

    // determinism
    FractureResult r2;
    fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
    fracture_mesh(&cube, &fs, NULL, 0, &r2, 0, err, sizeof err);
    bool same = r.count == r2.count;
    for (int i = 0; same && i < r.count; i++) {
        same = r.pieces[i].mesh.vert_count == r2.pieces[i].mesh.vert_count &&
               memcmp(r.pieces[i].mesh.co, r2.pieces[i].mesh.co, r.pieces[i].mesh.vert_count * sizeof(vec3)) == 0;
    }
    CHECK(same, "determinística (mesma semente = mesmas peças)");
    fracture_result_free(&r);
    fracture_result_free(&r2);

    // the margin: a gap of `margin` along every interior face (volume lost ~ margin * contact area)
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_PLAIN);
    fs.count = 20;
    fs.margin = 0.02f;
    ok = fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
    frac_check(&r, &c);
    double carea = 0.0;
    for (int i = 0; i < r.contact_count; i++) carea += r.contacts[i].area;
    double lost = 8.0 - c.vol_sum;
    CHECK(ok && c.open_pieces == 0 && lost > 0.7 * carea * 0.02 && lost < 1.3 * carea * 0.02,
          "margem: volume perdido %.4f ~ margem x área %.4f", lost, carea * 0.02);
    fracture_result_free(&r);

    // a concave mesh (torus): islands, closed, volume
    Mesh torus;
    frac_mesh_of(&torus, PRIM_TORUS);
    double vt = fracture_mesh_volume(&torus, NULL);
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_PLAIN);
    fs.count = 12;
    fs.margin = 0.0f;
    ok = fracture_mesh(&torus, &fs, NULL, 0, &r, 0, err, sizeof err);
    frac_check(&r, &c);
    CHECK(ok && fabs(c.vol_sum - vt) < 1e-4 * fabs(vt) + 1e-6, "toro: volume %.6f de %.6f", c.vol_sum, vt);
    CHECK(c.open_pieces == 0, "toro: peças fechadas (%d abertas, %d arestas)", c.open_pieces, c.bad_edges);
    fracture_result_free(&r);

    // an open mesh (a plane): solidified, pieces closed
    Mesh plane;
    frac_mesh_of(&plane, PRIM_PLANE);
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_GLASS);
    fs.impact = v3(0.2f, 0.1f, 0.0f);
    fs.margin = 0.0f;
    fs.impact_normal = v3(0, 0, 1);
    ok = fracture_mesh(&plane, &fs, NULL, 0, &r, 0, err, sizeof err);
    frac_check(&r, &c);
    CHECK(ok && !r.closed_input && r.count >= 30, "vidro num plano: %d estilhaços", r.count);
    CHECK(c.open_pieces == 0, "vidro: estilhaços fechados (%d abertos)", c.open_pieces);
    CHECK(fabs(c.vol_sum - r.input_volume) < 1e-3 * r.input_volume, "vidro: volume %.6g de %.6g", c.vol_sum, r.input_volume);
    fracture_result_free(&r);

    // wood: pieces longer along the grain
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_WOOD);
    fs.count = 30;
    fs.noise = fs.edge_noise = 0.0f;
    fs.grain = v3(0, 0, 1);
    fs.margin = 0.0f;
    ok = fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
    double ez = 0, exy = 0;
    for (int i = 0; ok && i < r.count; i++) {
        const Mesh* m = &r.pieces[i].mesh;
        ez += m->bmax.z - m->bmin.z;
        exy += ((m->bmax.x - m->bmin.x) + (m->bmax.y - m->bmin.y)) * 0.5;
    }
    CHECK(ok && ez > 1.8 * exy, "madeira: lascas ao longo da fibra (z %.3f, xy %.3f)", ez, exy);
    frac_check(&r, &c);
    CHECK(c.open_pieces == 0 && fabs(c.vol_sum - 8.0) < 1e-3, "madeira: fechadas, volume %.5f", c.vol_sum);
    fracture_result_free(&r);

    // recursion: more pieces, smaller ones near the big
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_PLAIN);
    fs.count = 10;
    fs.recursion = 1;
    fs.recursion_count = 6;
    fs.recursion_chance = 0.5f;
    fs.margin = 0.0f;
    ok = fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
    frac_check(&r, &c);
    int lvl1 = 0;
    for (int i = 0; i < r.count; i++) lvl1 += r.pieces[i].level == 1;
    CHECK(ok && lvl1 >= 10 && r.count > 15, "recursão: %d peças, %d do nível 1", r.count, lvl1);
    CHECK(c.open_pieces == 0 && fabs(c.vol_sum - 8.0) < 1e-3, "recursão: fechadas, volume %.5f", c.vol_sum);
    fracture_result_free(&r);

    // settings round trip
    char buf[2048];
    fracture_settings_defaults(&fs);
    fs.count = 77;
    fs.grain = v3(1, 0, 0);
    fs.split_islands = false;
    fracture_settings_params(&fs, buf, sizeof buf);
    FractureSettings fs2;
    fracture_settings_defaults(&fs2);
    fracture_settings_set_params(&fs2, buf);
    CHECK(fs2.count == 77 && fs2.grain.x == 1.0f && !fs2.split_islands, "ajustes por nome ida e volta");
    mesh_free(&cube);
    mesh_free(&torus);
    mesh_free(&plane);
}

// bench-fracture [pieces] [Mtri]: a UV sphere of ~100 k triangles in 500 pieces.
static void bench_fracture(int pieces, double mtri) {
    int seg = (int)sqrt(mtri * 1e6); // segments x rings / 2 x 2 triangles
    if (seg < 8) seg = 8;
    Scene s;
    scene_init_empty(&s);
    int o = scene_add_uv_sphere(&s, seg, seg / 2, 1.0f, v3(0, 0, 0));
    const Mesh* m = &s.meshes[s.objects[o].mesh];
    printf("esfera %u triângulos, %d peças\n", m->tri_count, pieces);
    for (int pat = 0; pat < FRAC_PAT_COUNT; pat++) {
        FractureSettings fs;
        fracture_settings_defaults(&fs);
        fracture_settings_pattern(&fs, pat);
        fs.count = pieces;
        fs.use_impact = true;
        fs.impact = v3(0, 0, 1);
        FractureResult r;
        char err[128];
        double best = 1e30;
        int count = 0, contacts = 0;
        for (int rep = 0; rep < 3; rep++) {
            double t = tl_time_seconds();
            bool ok = fracture_mesh(m, &fs, NULL, 0, &r, 0, err, sizeof err);
            t = (tl_time_seconds() - t) * 1000.0;
            if (t < best) best = t;
            count = r.count;
            contacts = r.contact_count;
            if (ok) {
                FracCheck c;
                if (rep == 0) {
                    frac_check(&r, &c);
                    printf("  %-18s %4d peças, %5d contatos, %d abertas, volume %.5f (de %.5f), falhas %d\n",
                           TR(fracture_pattern_name(pat)), count, contacts, c.open_pieces, c.vol_sum, r.input_volume,
                           r.failed_faces);
                }
            }
            fracture_result_free(&r);
        }
        printf("  %-18s %.1f ms\n", TR(fracture_pattern_name(pat)), best);
    }
    scene_clear(&s);
}

static void frac_debug(void);
static void frac_prof(void);
static void frac_debug_open(const Mesh* m);
static void test_destruction_scene(void);
static void test_foliage(void);
static void test_bricks(void);
static void test_destruction_solver(void);
static void bench_foliage(int n);
static void test_destruction_all(void) {
    test_fracture_basic();
    test_destruction_scene();
    test_bricks();
    test_destruction_solver();
    test_foliage();
}

static int test_destruction_main(int argc, char** argv) {
    if (strcmp(argv[1], "destruction-prof") == 0) {
        frac_prof();
        return 0;
    }
    if (strcmp(argv[1], "destruction-debug") == 0) {
        frac_debug();
        return 0;
    }
    if (strcmp(argv[1], "bench-foliage") == 0) {
        bench_foliage(argc > 2 ? atoi(argv[2]) : 100);
        return 0;
    }
    if (strcmp(argv[1], "foliage") == 0) {
        test_foliage();
        printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
        return g_failed ? 1 : 0;
    }
    if (strcmp(argv[1], "bench-fracture") == 0) {
        bench_fracture(argc > 2 ? atoi(argv[2]) : 500, argc > 3 ? atof(argv[3]) : 0.1);
        return 0;
    }
    test_destruction_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

static void frac_debug(void) {
    Mesh cube;
    frac_mesh_of(&cube, PRIM_CUBE);
    const float nz[4][2] = { { 0, 0 }, { 0.06f, 0 }, { 0, 0.03f }, { 0.06f, 0.03f } };
    for (int k = 0; k < 4; k++)
        for (int pat = 0; pat < 3; pat++) {
            FractureSettings fs;
            fracture_settings_defaults(&fs);
            fracture_settings_pattern(&fs, pat == 0 ? FRAC_PAT_STONE : (pat == 1 ? FRAC_PAT_WOOD : FRAC_PAT_PLAIN));
            fs.count = 30;
            fs.margin = 0;
            fs.noise = nz[k][0];
            fs.edge_noise = nz[k][1];
            FractureResult r;
            char err[64];
            fracture_mesh(&cube, &fs, NULL, 0, &r, 0, err, sizeof err);
            FracCheck c;
            frac_check(&r, &c);
            printf("pat %d noise %.2f edge %.2f: %d peças, %d abertas (%d arestas), vol %.5f, falhas %d\n", pat, nz[k][0], nz[k][1],
                   r.count, c.open_pieces, c.bad_edges, c.vol_sum, r.failed_faces);
            printf("   descartadas %d (vol %g)\n", r.dropped, r.dropped_volume);
            for (int i = 0; i < r.count; i++)
                if (!frac_closed(&r.pieces[i].mesh, NULL)) {
                    printf("   peça %d aberta\n", i);
                    frac_debug_open(&r.pieces[i].mesh);
                }
            fracture_result_free(&r);
        }
    mesh_free(&cube);
}

static void frac_debug_open(const Mesh* m) {
    for (uint32_t f = 0; f < m->face_count; f++) {
        uint32_t s = m->face_start[f], k = m->face_size[f];
        for (uint32_t i = 0; i < k; i++) {
            uint32_t a = m->loops[s + i], b = m->loops[s + (i + 1) % k];
            int same = 0, rev = 0;
            for (uint32_t g = 0; g < m->face_count; g++) {
                uint32_t gs = m->face_start[g], gk = m->face_size[g];
                for (uint32_t j = 0; j < gk; j++) {
                    uint32_t c = m->loops[gs + j], d = m->loops[gs + (j + 1) % gk];
                    same += c == a && d == b;
                    rev += c == b && d == a;
                }
            }
            if (same != 1 || rev != 1)
                printf("    face %u (mat %d, n %u) edge %u->%u same %d rev %d  (%.4f %.4f %.4f)-(%.4f %.4f %.4f)\n", f, m->face_mat[f], k, a, b,
                       same, rev, m->co[a].x, m->co[a].y, m->co[a].z, m->co[b].x, m->co[b].y, m->co[b].z);
        }
    }
}

static void frac_prof(void) {
    Scene s;
    scene_init_empty(&s);
    int o = scene_add_uv_sphere(&s, 64, 32, 1.0f, v3(0, 0, 0));
    const Mesh* m = &s.meshes[s.objects[o].mesh];
    const float nz[3][2] = { { 0.06f, 0 }, { 0, 0.03f }, { 0.06f, 0.03f } };
    for (int k = 0; k < 3; k++) {
        FractureSettings fs;
        fracture_settings_defaults(&fs);
        fs.count = 100;
        fs.noise = nz[k][0];
        fs.edge_noise = nz[k][1];
        FractureResult r;
        char err[64];
        double t = tl_time_seconds();
        fracture_mesh(m, &fs, NULL, 0, &r, 0, err, sizeof err);
        uint32_t tris = 0;
        for (int i = 0; i < r.count; i++) tris += r.pieces[i].mesh.tri_count;
        printf("noise %.2f edge %.2f: %.1f ms, %d peças, %u triângulos\n", nz[k][0], nz[k][1], (tl_time_seconds() - t) * 1000, r.count, tris);
        fracture_result_free(&r);
    }
    scene_clear(&s);
}

// --- Destruction in the scene ------------------------------------------------------------------------------------------
#include "../src/destruction.h"

static RigidContact g_fake_contacts[16];
static int g_fake_contact_count;
static RigidBreak g_fake_breaks[16];
static int g_fake_break_count;
static int fake_contacts(const struct Scene* s, const RigidContact** out) {
    (void)s;
    *out = g_fake_contacts;
    return g_fake_contact_count;
}
static int fake_breaks(const struct Scene* s, const RigidBreak** out) {
    (void)s;
    *out = g_fake_breaks;
    return g_fake_break_count;
}

static void destr_eval(Scene* s, int frame) {
    s->frame_current = frame;
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
}

static void destr_free_meshes(Scene* s) {
    int freed[4096];
    int n = destruction_take_freed_meshes(s, freed, 4096);
    for (int i = 0; i < n; i++) mesh_free(&s->meshes[freed[i]]);
}

static int destr_count_broken(const Scene* s, uint32_t id) {
    int n = 0;
    for (int c = 0; c < s->rigid.constraint_count; c++)
        if (DESTR_GROUP_ID(s->rigid.constraints[c].group) == id && !s->rigid.constraints[c].enabled) n++;
    return n;
}

static int destr_obj(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (strcmp(s->objects[i].name, name) == 0) return i;
    return -1;
}

#define DTRACE(n) do { if (getenv("TLENDER_DTRACE")) { printf("  [%d]\n", n); fflush(stdout); } } while (0)
static void test_destruction_scene(void) {
    printf("-- destruição: peças, cola, dano, fratura dinâmica\n");
    Scene s;
    scene_init_default(&s);
    int cube = 0;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) cube = i;
    int before = s.object_count;
    FractureSettings fs;
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_PLAIN);
    fs.count = 20;
    fs.margin = 0.0f;
    DestrGlue gl;
    destr_glue_defaults(&gl);
    gl.debris_max = 200;
    char err[128];
    DTRACE(1);
    int di = destruction_fracture(&s, cube, &fs, &gl, NULL, 0, 0, err, sizeof err);
    CHECK(di == 0, "fraturar o cubo (%s)", err);
    const Destructible* t = destruction_get(&s, di);
    if (!t) {
        scene_clear(&s);
        return;
    }
    DTRACE(2);
    CHECK(t->piece_count >= 15 && t->glue_count >= t->piece_count - 1, "%d peças, %d colas", t->piece_count, t->glue_count);
    CHECK(s.object_count == before + t->piece_count + 1, "objetos das peças e dos detritos (%d)", s.object_count - before);
    int src = destr_obj(&s, t->object);
    CHECK(src >= 0 && s.objects[src].hide, "o objeto inteiro fica oculto");
    double vol = 0.0;
    int with_rigid = 0, interior_ok = 0;
    for (int k = 0; k < t->piece_count; k++) {
        int o = destr_obj(&s, t->pieces[k].name);
        if (o < 0) continue;
        const Object* ob = &s.objects[o];
        with_rigid += ob->rigid.type == RB_ACTIVE && ob->rigid.cluster == t->id && ob->rigid.start_deactivated;
        vol += fracture_mesh_volume(&s.meshes[ob->mesh], NULL);
        int im = ob->slot_count > 1 ? ob->mat_slots[1] : -1;
        interior_ok += im >= 0 && strcmp(s.materials[im].name, "Interior") == 0;
    }
    CHECK(with_rigid == t->piece_count, "peças com corpo rígido dormindo até o impacto (%d)", with_rigid);
    CHECK(fabs(vol - 8.0) < 1e-3, "volume das peças %.5f", vol);
    CHECK(interior_ok == t->piece_count, "slot Interior com o material (%d)", interior_ok);
    int glue_cons = 0;
    for (int c = 0; c < s.rigid.constraint_count; c++)
        glue_cons += DESTR_GROUP_ID(s.rigid.constraints[c].group) == t->id && s.rigid.constraints[c].type == RBC_FIXED &&
                     s.rigid.constraints[c].breakable;
    CHECK(glue_cons == t->glue_count, "restrições de cola no mundo (%d de %d)", glue_cons, t->glue_count);
    CHECK(scene_coll_find(&s, t->collection) > 0, "coleção das peças (%s)", t->collection);

    // the simulation with contacts from the test: frame 1 resets, then a hit on a piece
    DTRACE(3);
    destruction_set_event_sources(fake_contacts, fake_breaks);
    g_fake_contact_count = g_fake_break_count = 0;
    destr_eval(&s, 1);
    CHECK(destr_count_broken(&s, t->id) == 0, "quadro inicial: nenhuma cola quebrada");
    DTRACE(4);
    int p0 = destr_obj(&s, t->pieces[0].name);
    int nglue0 = 0;
    for (int g = 0; g < t->glue_count; g++) nglue0 += t->glues[g].a == 0 || t->glues[g].b == 0;
    g_fake_contact_count = 1;
    g_fake_contacts[0].a = p0;
    g_fake_contacts[0].b = -1;
    g_fake_contacts[0].point = object_world_pos(&s.objects[p0]);
    g_fake_contacts[0].normal = v3(0, 0, 1);
    g_fake_contacts[0].impulse = t->glues[0].threshold * 1e4f; // breaks every glue of piece 0
    destr_eval(&s, 2);
    g_fake_contact_count = 0;
    DTRACE(5);
    int broken2 = destr_count_broken(&s, t->id);
    CHECK(broken2 >= nglue0 && nglue0 > 0, "impacto acima do limite quebra a cola da peça (%d de %d)", broken2, nglue0);
    DestrStats st2;
    destruction_stats(&s, di, &st2);
    CHECK(st2.active > 0, "a peça atingida acorda (%d ativas)", st2.active);
    const DestrEvent* ev;
    int nev = destruction_frame_events(&s, &ev);
    int breaks = 0;
    for (int e = 0; e < nev; e++) breaks += ev[e].kind == DESTR_EV_GLUE_BREAK;
    CHECK(breaks == broken2, "eventos de quebra públicos (%d)", breaks);
    DestrStats st;
    destruction_stats(&s, di, &st);
    CHECK(st.debris == broken2 * gl.debris_per_break, "detritos lançados (%d)", st.debris);
    int weaker = 0;
    for (int g = 0; g < t->glue_count; g++)
        for (int c = 0; c < s.rigid.constraint_count; c++) {
            const RigidConstraint* rc = &s.rigid.constraints[c];
            if (DESTR_GROUP_ID(rc->group) != t->id || !rc->enabled) continue;
            int a = destr_obj(&s, t->pieces[t->glues[g].a].name), b = destr_obj(&s, t->pieces[t->glues[g].b].name);
            if (!((rc->object1 == a && rc->object2 == b) || (rc->object1 == b && rc->object2 == a))) continue;
            weaker += rc->breaking_threshold < t->glues[g].threshold * 0.999f;
        }
    CHECK(weaker > 0, "o dano se propaga: %d colas vizinhas enfraquecidas", weaker);
    g_fake_contact_count = 1;
    g_fake_contacts[0].impulse = 1e-3f;
    destr_eval(&s, 3);
    g_fake_contact_count = 0;
    CHECK(destr_count_broken(&s, t->id) == broken2, "contato fraco não quebra");
    int some = -1;
    for (int c = 0; c < s.rigid.constraint_count && some < 0; c++)
        if (DESTR_GROUP_ID(s.rigid.constraints[c].group) == t->id && s.rigid.constraints[c].enabled) some = c;
    g_fake_break_count = 1;
    g_fake_breaks[0].constraint = some;
    g_fake_breaks[0].impulse = 10.0f;
    destr_eval(&s, 4);
    g_fake_break_count = 0;
    CHECK(destr_count_broken(&s, t->id) == broken2 + 1, "quebra do solver entra no estado (%d)", destr_count_broken(&s, t->id));
    destr_eval(&s, 5);
    destr_eval(&s, 6);
    destr_eval(&s, 2);
    CHECK(destr_count_broken(&s, t->id) == broken2, "quadro 2 restaurado do cache");
    destr_eval(&s, 6);
    CHECK(destr_count_broken(&s, t->id) == broken2 + 1, "quadro 6 restaurado");
    destr_eval(&s, 1);
    destruction_stats(&s, di, &st2);
    CHECK(destr_count_broken(&s, t->id) == 0 && st2.active == 0, "volta ao início: tudo colado e dormindo");
    uint8_t states[10];
    const SimType* stype = sim_type_find("DESTRUCTION");
    CHECK(stype && stype->frame_states(&s, di, 1, 10, states) == 10 && states[0] == SIM_FRAME_CACHED &&
              states[5] == SIM_FRAME_CACHED && states[7] == SIM_FRAME_NONE,
          "estados da barra de cache");

    DTRACE(6);
    DestructionData* cp = destruction_data_copy(s.destruction);
    CHECK(cp && cp->count == 1 && cp->items[0].piece_count == t->piece_count && cp->items[0].glue_count == t->glue_count &&
              memcmp(cp->items[0].glues, t->glues, sizeof *t->glues * (size_t)t->glue_count) == 0,
          "cópia do desfazer");
    destruction_data_free(cp);
    const char* path = "destruction_test.tlend";
    char ferr[256];
    View3D view;
    view3d_init(&view);
    CHECK(scene_save_file(&s, &view, path, ferr, sizeof ferr), "salvar .tlend (%s)", ferr);
    DTRACE(7);
    Scene l;
    scene_init_empty(&l);
    bool loaded = scene_load_file(&l, NULL, path, ferr, sizeof ferr);
    CHECK(loaded, "abrir .tlend (%s)", ferr);
    const Destructible* lt = destruction_get(&l, 0);
    CHECK(lt && lt->piece_count == t->piece_count && lt->glue_count == t->glue_count && strcmp(lt->object, t->object) == 0 &&
              lt->fracture.count == t->fracture.count && lt->glue.strength == t->glue.strength && lt->id == t->id,
          ".tlend v43 ida e volta");
    if (lt) {
        bool same = true;
        for (int k = 0; k < t->piece_count && same; k++)
            same = strcmp(lt->pieces[k].name, t->pieces[k].name) == 0 && fabsf(lt->pieces[k].volume - t->pieces[k].volume) < 1e-6f;
        CHECK(same, "peças do arquivo");
    }
    scene_clear(&l);
    remove(path);

    // dynamic fracture: whole until an impact, then the pieces swap in
    DTRACE(8);
    DestrGlue dg = gl;
    dg.dynamic = true;
    dg.dynamic_impulse = 5.0f;
    int src0 = destr_obj(&s, t->object);
    di = destruction_fracture(&s, src0, &fs, &dg, NULL, 0, 0, err, sizeof err);
    destr_free_meshes(&s);
    t = destruction_get(&s, di);
    CHECK(di == 0 && t && t->glue.dynamic, "fratura dinâmica refeita (%s)", err);
    if (!t) {
        scene_clear(&s);
        return;
    }
    src0 = destr_obj(&s, t->object);
    destr_eval(&s, 1);
    int hidden = 0;
    for (int i = 0; i < s.object_count; i++)
        hidden += s.objects[i].rigid.cluster == t->id && i != src0 && s.objects[i].hide && s.objects[i].rigid.type == RB_NONE;
    CHECK(!s.objects[src0].hide && s.objects[src0].rigid.type == RB_ACTIVE && hidden == t->piece_count,
          "inteiro visível e ativo, peças à espera (%d)", hidden);
    g_fake_contact_count = 1;
    g_fake_contacts[0].a = src0;
    g_fake_contacts[0].b = -1;
    g_fake_contacts[0].point = v3(1, 0, 0);
    g_fake_contacts[0].impulse = 2.0f;
    destr_eval(&s, 2);
    CHECK(!s.objects[src0].hide, "impacto fraco: continua inteiro");
    g_fake_contacts[0].impulse = 50.0f;
    destr_eval(&s, 3);
    g_fake_contact_count = 0;
    int shown = 0;
    for (int i = 0; i < s.object_count; i++)
        shown += s.objects[i].rigid.cluster == t->id && i != src0 && !s.objects[i].hide && s.objects[i].rigid.type == RB_ACTIVE;
    CHECK(s.objects[src0].hide && s.objects[src0].rigid.type == RB_NONE && shown == t->piece_count,
          "impacto forte: as peças entram (%d)", shown);
    nev = destruction_frame_events(&s, &ev);
    int swaps = 0;
    for (int e = 0; e < nev; e++) swaps += ev[e].kind == DESTR_EV_SWAP;
    CHECK(swaps == 1 && destr_count_broken(&s, t->id) > 0, "evento de troca e cola quebrada no impacto");
    destr_eval(&s, 1);
    CHECK(!s.objects[src0].hide && s.objects[src0].rigid.type == RB_ACTIVE, "voltar ao início desfaz a troca");

    // remove: pieces and debris gone, the source shown
    DTRACE(9);
    int pieces_before = t->piece_count;
    destruction_remove(&s, di, false);
    destr_free_meshes(&s);
    src0 = -1;
    for (int i = 0; i < s.object_count; i++)
        if (s.objects[i].type == OBJ_MESH) src0 = i;
    CHECK(s.object_count == before && src0 >= 0 && !s.objects[src0].hide && destruction_get(&s, 0) == NULL,
          "remover a destruição (%d peças apagadas)", pieces_before);
    int glue_left = 0;
    for (int c = 0; c < s.rigid.constraint_count; c++) glue_left += s.rigid.constraints[c].group != 0;
    CHECK(glue_left == 0, "colas removidas");
    destruction_set_event_sources(NULL, NULL);
    scene_clear(&s);
}

// --- Foliage -------------------------------------------------------------------------------------------------------------
#include "../src/foliage.h"

static int fol_wind(Scene* s, float strength) {
    int e = scene_add_empty(s, v3(-5, 0, 1));
    Object* o = &s->objects[e];
    phys_field_defaults(&o->field, FIELD_WIND);
    o->field.strength = strength;
    o->field.noise = 0.0f;
    o->field.flow = 0.0f;
    o->rot = v3(0, TL_PI * 0.5f, 0); // its Z along +X
    return e;
}

// A thin upright rod (a box) as a mesh plant with one detected segment.
static int fol_rod(Scene* s, float h, float r, int bands, int* plant) {
    int o = scene_add_primitive(s, PRIM_CYLINDER, v3(0, 0, 0));
    Object* ob = &s->objects[o];
    Mesh* m = &s->meshes[ob->mesh];
    for (uint32_t i = 0; i < m->vert_count; i++) m->co[i] = v3(m->co[i].x * r, m->co[i].y * r, (m->co[i].z + 1.0f) * 0.5f * h);
    mesh_rebuild(m);
    FoliagePhys ph;
    foliage_phys_defaults(&ph, PLANT_TREE);
    ph.damping = 0.01f;
    ph.substeps = 16;
    ph.stiffness = 1e-5f; // about 1.6 Hz: well sampled at 24 frames per second
    ph.gust = 0.0f;
    *plant = foliage_make_plant(s, o, &ph, bands > 0 ? h / bands * 1.0001f : h * 2.0f);
    return o;
}

static void test_foliage(void) {
    printf("-- vegetação: gerador, vento, frequência, colisão, quebra, folhas\n");
    // generator
    Scene s;
    scene_init_empty(&s);
    FoliageGen g;
    foliage_gen_defaults(&g, PLANT_TREE);
    int tree = foliage_add_plant(&s, &g, NULL, v3(0, 0, 0));
    int pi = foliage_find(&s, tree);
    const FoliagePlant* p = foliage_get(&s, pi);
    const Mesh* tm = &s.meshes[s.objects[tree].mesh];
    CHECK(tree >= 0 && p && p->seg_count > 50 && p->leaf_count > 200, "árvore gerada: %d segmentos, %d folhas", p ? p->seg_count : 0,
          p ? p->leaf_count : 0);
    bool order = true;
    for (int i = 0; p && i < p->seg_count; i++) order &= p->seg[i].parent < i;
    CHECK(order, "pais antes dos filhos");
    CHECK(p && p->bind_count == tm->vert_count, "cada vértice ligado ao seu segmento (%u de %u)", p ? p->bind_count : 0, tm->vert_count);
    float zmax = -1e9f;
    for (uint32_t i = 0; i < tm->vert_count; i++) zmax = fmaxf(zmax, tm->co[i].z);
    CHECK(zmax > g.height * 0.9f && zmax < g.height * 2.0f, "altura %.2f", zmax);
    FoliageGen gb, gg;
    foliage_gen_defaults(&gb, PLANT_BUSH);
    foliage_gen_defaults(&gg, PLANT_GRASS);
    int bush = foliage_add_plant(&s, &gb, NULL, v3(4, 0, 0));
    int grass = foliage_add_plant(&s, &gg, NULL, v3(-4, 0, 0));
    const FoliagePlant* pg = foliage_get(&s, foliage_find(&s, grass));
    CHECK(bush >= 0 && grass >= 0 && pg && pg->seg_count >= gg.count * 2, "arbusto e grama (%d segmentos de grama)", pg ? pg->seg_count : 0);
    // the same settings, the same plant
    Scene s2;
    scene_init_empty(&s2);
    int tree2 = foliage_add_plant(&s2, &g, NULL, v3(0, 0, 0));
    CHECK(s2.meshes[s2.objects[tree2].mesh].vert_count == tm->vert_count &&
              memcmp(s2.meshes[s2.objects[tree2].mesh].co, tm->co, tm->vert_count * sizeof(vec3)) == 0,
          "gerador determinístico");
    scene_clear(&s2);

    // wind: the tree bends along it, the deformed mesh follows
    int wind = fol_wind(&s, 8.0f);
    vec3 tip0;
    s.frame_current = 1;
    anim_evaluate_scene(&s, 1);
    scene_evaluate(&s, -1);
    foliage_segment_state(&s, pi, p->seg_count - 1, &tip0, NULL);
    vec3 tips[60];
    for (int f = 2; f <= 60; f++) {
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
        foliage_segment_state(&s, pi, p->seg_count - 1, &tips[f - 1], NULL);
    }
    float dx = tips[59].x - tip0.x;
    CHECK(dx > 0.01f, "o vento empurra o galho para +X (%.4f m)", dx);
    const Mesh* dm = tm->deformed;
    CHECK(tm->deform_on && dm && dm->vert_count == tm->vert_count, "malha deformada da árvore");
    float mdx = 0.0f;
    for (uint32_t i = 0; dm && i < dm->vert_count; i++) mdx += dm->co[i].x - tm->co[i].x;
    CHECK(mdx > 0.0f, "vértices seguem o vento (%.3f)", mdx);
    // cache: back to frame 30 and on to 60 again
    s.frame_current = 30;
    anim_evaluate_scene(&s, 30);
    scene_evaluate(&s, -1);
    vec3 t30;
    foliage_segment_state(&s, pi, p->seg_count - 1, &t30, NULL);
    CHECK(v3_len(v3_sub(t30, tips[29])) < 1e-6f, "quadro 30 restaurado do cache");
    // a jump without the frames in between (catch_up replays them): the same pose as playing
    sim_reset_all(&s);
    int simulated = sim_catch_up(&s, 45);
    s.frame_current = 45;
    anim_evaluate_scene(&s, 45);
    scene_evaluate(&s, -1);
    vec3 t45;
    foliage_segment_state(&s, pi, p->seg_count - 1, &t45, NULL);
    CHECK(simulated > 0 && v3_len(v3_sub(t45, tips[44])) < 1e-5f, "pulo para o quadro 45 = tocado (%d quadros, %g)", simulated,
          v3_len(v3_sub(t45, tips[44])));
    FoliageStats fst;
    foliage_stats(&s, pi, &fst);
    CHECK(fst.frames_cached >= 45, "quadros no cache (%d)", fst.frames_cached);
    s.objects[wind].field.type = FIELD_NONE;
    scene_clear(&s);

    // natural frequency of one rod: free oscillation after a push
    scene_init_empty(&s);
    int rp = -1;
    fol_rod(&s, 2.0f, 0.03f, 0, &rp);
    const FoliagePlant* rod = foliage_get(&s, rp);
    CHECK(rp >= 0 && rod && rod->seg_count == 1, "esqueleto detectado de uma haste: 1 segmento (%d)", rod ? rod->seg_count : 0);
    int w2 = fol_wind(&s, 20.0f);
    s.fps = 24.0f;
    float xs[400];
    for (int f = 1; f <= 400; f++) {
        if (f == 6) s.objects[w2].field.type = FIELD_NONE; // the push ends
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
        vec3 tp;
        foliage_segment_state(&s, rp, 0, &tp, NULL);
        xs[f - 1] = tp.x;
    }
    float freq = foliage_segment_frequency(&s, rp, 0);
    // zero crossings (downward) after the push
    int first = -1, last = -1, cycles = 0;
    for (int f = 10; f < 399; f++)
        if (xs[f] > 0.0f && xs[f + 1] <= 0.0f) {
            float t = f + xs[f] / (xs[f] - xs[f + 1]);
            if (first < 0) first = (int)(t * 1000);
            else cycles++;
            last = (int)(t * 1000);
        }
    float measured = cycles > 0 ? cycles / ((last - first) / 1000.0f / 24.0f) : 0.0f;
    CHECK(freq > 0.2f && freq < 6.0f && fabsf(measured - freq) < 0.05f * freq, "frequência natural: %.3f Hz medida, %.3f Hz esperada",
          measured, freq);
    scene_clear(&s);

    // a collider pushes the rod out
    scene_init_empty(&s);
    rp = -1;
    int ro = fol_rod(&s, 2.0f, 0.03f, 0, &rp);
    (void)ro;
    int box = scene_add_primitive(&s, PRIM_CUBE, v3(0.3f, 0, 1.9f));
    s.objects[box].scale = v3(0.4f, 0.4f, 0.4f);
    s.objects[box].collision.use = true;
    for (int f = 1; f <= 12; f++) {
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
    }
    vec3 tip;
    foliage_segment_state(&s, rp, 0, &tip, NULL);
    CHECK(tip.x < -0.1f + 0.0f || tip.z < 1.5f, "a haste sai do colisor (ponta em %.3f %.3f)", tip.x, tip.z);
    scene_clear(&s);

    // breaking and leaves: a strong wind on a breakable tree
    scene_init_empty(&s);
    FoliagePhys ph;
    foliage_phys_defaults(&ph, PLANT_TREE);
    ph.breakable = true;
    ph.strength = 0.02f; // brittle
    ph.leaf_hold = 0.05f;
    foliage_gen_defaults(&g, PLANT_TREE);
    g.levels = 2;
    tree = foliage_add_plant(&s, &g, &ph, v3(0, 0, 0));
    pi = foliage_find(&s, tree);
    fol_wind(&s, 25.0f);
    int nbreak_ev = 0, nleaf_ev = 0;
    for (int f = 1; f <= 48; f++) {
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
        const DestrEvent* ev;
        int n = destruction_frame_events(&s, &ev);
        for (int e = 0; e < n; e++) {
            nbreak_ev += ev[e].kind == DESTR_EV_BRANCH_BREAK;
            nleaf_ev += ev[e].kind == DESTR_EV_LEAF_DROP;
        }
    }
    foliage_stats(&s, pi, &fst);
    CHECK(fst.broken > 0 && nbreak_ev == fst.broken, "galhos quebram pelo momento fletor (%d, %d eventos)", fst.broken, nbreak_ev);
    CHECK(fst.falling_leaves > 0 && nleaf_ev > 0, "folhas se soltam (%d, %d eventos)", fst.falling_leaves, nleaf_ev);
    const Mesh* bm = &s.meshes[s.objects[tree].mesh];
    float minz = 1e9f;
    for (uint32_t i = 0; bm->deformed && i < bm->deformed->vert_count; i++) minz = fminf(minz, bm->deformed->co[i].z);
    CHECK(minz > -0.05f, "o que caiu fica no chão (z mínimo %.3f)", minz);
    scene_clear(&s);

    // destroy: every branch off
    scene_init_empty(&s);
    foliage_gen_defaults(&g, PLANT_TREE);
    g.levels = 2;
    tree = foliage_add_plant(&s, &g, NULL, v3(0, 0, 0));
    pi = foliage_find(&s, tree);
    for (int f = 1; f <= 3; f++) {
        if (f == 2) foliage_destroy(&s, pi);
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        scene_evaluate(&s, -1);
    }
    foliage_stats(&s, pi, &fst);
    CHECK(fst.broken == g.branches + 1 && fst.falling_leaves > fst.leaves / 3, "destruir a árvore: %d galhos, %d folhas caindo",
          fst.broken, fst.falling_leaves);
    // file round trip (generated plants come back from their settings)
    View3D view;
    view3d_init(&view);
    char ferr[256];
    CHECK(scene_save_file(&s, &view, "foliage_test.tlend", ferr, sizeof ferr), "salvar (%s)", ferr);
    Scene l;
    scene_init_empty(&l);
    CHECK(scene_load_file(&l, NULL, "foliage_test.tlend", ferr, sizeof ferr), "abrir (%s)", ferr);
    const FoliagePlant* lp = foliage_get(&l, 0);
    p = foliage_get(&s, pi);
    int lo = lp ? foliage_find(&l, 0) : -1;
    (void)lo;
    CHECK(lp && lp->seg_count == p->seg_count && lp->leaf_count == p->leaf_count && lp->bind_count == p->bind_count &&
              lp->gen.levels == p->gen.levels && lp->phys.stiffness == p->phys.stiffness,
          ".tlend v43: planta ida e volta");
    FoliageData* fc = foliage_data_copy(s.foliage);
    CHECK(fc && fc->count == 1 && fc->items[0].seg_count == p->seg_count, "cópia do desfazer");
    foliage_data_free(fc);
    scene_clear(&l);
    remove("foliage_test.tlend");
    scene_clear(&s);
}

// bench-foliage [plants]: a grove of trees in a gusty wind, ms per frame (simulation + deformation).
static void bench_foliage(int n) {
    Scene s;
    scene_init_empty(&s);
    FoliageGen g;
    foliage_gen_defaults(&g, PLANT_TREE);
    int side = (int)ceil(sqrt((double)n));
    double t = tl_time_seconds();
    for (int i = 0; i < n; i++) {
        g.seed = i;
        foliage_add_plant(&s, &g, NULL, v3((float)(i % side) * 6.0f, (float)(i / side) * 6.0f, 0));
    }
    double tgen = tl_time_seconds() - t;
    fol_wind(&s, 8.0f);
    long verts = 0, segs = 0, leaves = 0;
    for (int i = 0; i < s.foliage->count; i++) {
        segs += s.foliage->items[i].seg_count;
        leaves += s.foliage->items[i].leaf_count;
        verts += s.foliage->items[i].bind_count;
    }
    printf("%d árvores: %ld segmentos, %ld folhas, %ld vértices (gerar %.0f ms)\n", n, segs, leaves, verts, tgen * 1000);
    s.frame_current = 1;
    scene_evaluate(&s, -1);
    printf("  frequências da 1a árvore: tronco %.2f Hz, galho %.2f Hz, ponta %.2f Hz\n", foliage_segment_frequency(&s, 0, 0),
           foliage_segment_frequency(&s, 0, s.foliage->items[0].seg_count / 3),
           foliage_segment_frequency(&s, 0, s.foliage->items[0].seg_count - 1));
    double best = 1e30, sum = 0;
    int frames = 48;
    for (int f = 1; f <= frames; f++) {
        s.frame_current = f;
        anim_evaluate_scene(&s, (float)f);
        double a = tl_time_seconds();
        scene_evaluate(&s, -1);
        double dt = (tl_time_seconds() - a) * 1000.0;
        if (f > 2) {
            sum += dt;
            if (dt < best) best = dt;
        }
    }
    printf("  por quadro: média %.2f ms, melhor %.2f ms (simulação + deformação)\n", sum / (frames - 2), best);
    scene_clear(&s);
}

// With the real rigid solver (the stub moves nothing): a fractured cube dropped on a ground box.
static int solver_ground(Scene* s) {
    int g = scene_add_primitive(s, PRIM_CUBE, v3(0, 0, -0.25f));
    if (g < 0) return -1;
    Object* o = &s->objects[g];
    o->scale = v3(20, 20, 0.25f); // the box is 2 m: 40 x 40 x 0.5 m, top at z = 0
    rigid_body_defaults(&o->rigid, RB_PASSIVE);
    o->rigid.shape = RB_SHAPE_BOX;
    return g;
}

static bool solver_present(void) {
    Scene s;
    scene_init_empty(&s);
    int b = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 5));
    bool moved = false;
    if (b >= 0) {
        rigid_body_defaults(&s.objects[b].rigid, RB_ACTIVE);
        for (int f = 1; f <= 12; f++) destr_eval(&s, f);
        moved = object_world_pos(&s.objects[b]).z < 4.5f;
    }
    scene_clear(&s);
    return moved;
}

typedef struct DropResult {
    int pieces, broken, glues, active, swapped, moved;
    float min_z, mean_z, spread; // spread: the largest change of a distance between two pieces
} DropResult;

static void solver_drop(float strength, bool activate_on_hit, int frames, int mode, DropResult* r) { // mode 1: a ball falls on it; 2: dynamic
    memset(r, 0, sizeof *r);
    Scene s;
    scene_init_empty(&s);
    solver_ground(&s);
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 3));
    FractureSettings fs;
    fracture_settings_defaults(&fs);
    fracture_settings_pattern(&fs, FRAC_PAT_PLAIN);
    fs.count = 16;
    fs.margin = 0.0f;
    DestrGlue gl;
    destr_glue_defaults(&gl);
    gl.strength = strength;
    gl.activate_on_hit = activate_on_hit;
    gl.debris = false;
    gl.damage_spread = 0;
    gl.impact_damage = 0;
    gl.dynamic = mode == 2;
    char err[128];
    int di = destruction_fracture(&s, cube, &fs, &gl, NULL, 0, 0, err, sizeof err);
    const Destructible* t = destruction_get(&s, di);
    if (!t) {
        scene_clear(&s);
        return;
    }
    int obj[64], n = t->piece_count < 64 ? t->piece_count : 64;
    vec3 p0[64];
    for (int k = 0; k < n; k++) {
        obj[k] = destr_obj(&s, t->pieces[k].name);
        p0[k] = object_world_pos(&s.objects[obj[k]]);
    }
    uint32_t id = t->id;
    r->glues = t->glue_count;
    if (mode == 1) {
        int ball = scene_add_primitive(&s, PRIM_UV_SPHERE, v3(-4.0f, 0.1f, 3.4f));
        rigid_body_defaults(&s.objects[ball].rigid, RB_ACTIVE);
        s.objects[ball].rigid.shape = RB_SHAPE_SPHERE;
        s.objects[ball].rigid.mass = 5000.0f;
    }
    int ball_obj = mode == 1 ? s.object_count - 1 : -1;
    for (int f = 1; f <= frames; f++) {
        destr_eval(&s, f);
        if (f == 1 && ball_obj >= 0) rigid_body_set_initial_velocity(&s, ball_obj, v3(12, 0, 0), v3(0, 0, 0)); // thrown at it
        if (getenv("TLENDER_DTRACE") && mode == 1) {
            DestrStats q;
            destruction_stats(&s, di, &q);
            int top = 0;
            for (int k = 1; k < n; k++)
                if (p0[k].z > p0[top].z) top = k;
            vec3 bp = object_world_pos(&s.objects[s.object_count - 1]), tp = object_world_pos(&s.objects[obj[top]]);
            printf("   f%d bola z %.3f ativas %d quebradas %d topo %.3f %.3f %.3f en %d tipo %d\n", f, bp.z, q.active, q.broken, tp.x,
                   tp.y, tp.z, s.objects[obj[top]].rigid.enabled, s.objects[obj[top]].rigid.type);
        }
    }
    r->pieces = n;
    r->broken = destr_count_broken(&s, id);
    DestrStats st;
    destruction_stats(&s, di, &st);
    r->active = st.active;
    r->swapped = st.swapped;
    r->min_z = 1e9f;
    for (int k = 0; k < n; k++) {
        vec3 p = object_world_pos(&s.objects[obj[k]]);
        r->min_z = fminf(r->min_z, p.z);
        r->mean_z += p.z / n;
        r->moved += v3_len(v3_sub(p, p0[k])) > 0.01f;
        for (int j = 0; j < k; j++) {
            float d0 = v3_len(v3_sub(p0[k], p0[j])), d1 = v3_len(v3_sub(p, object_world_pos(&s.objects[obj[j]])));
            r->spread = fmaxf(r->spread, fabsf(d1 - d0));
        }
    }
    destr_free_meshes(&s);
    scene_clear(&s);
}

static void test_destruction_solver(void) {
    printf("-- destruição: com o solver dos corpos rígidos\n");
    if (!solver_present()) {
        printf("   sem o solver dos corpos rígidos (stub): pulado\n");
        return;
    }
    DropResult r;
    // asleep until hit, nothing hits it: the pieces stay where they are
    solver_drop(200.0f, true, 30, 0, &r);
    CHECK(r.pieces >= 10 && fabsf(r.mean_z - 3.0f) < 0.6f && r.spread < 1e-3f,
          "dormindo: as peças ficam no ar (z médio %.3f, desvio %.4f)", r.mean_z, r.spread);
    // strong glue: the cube falls and lands in one piece
    solver_drop(1e7f, false, 60, 0, &r);
    CHECK(r.mean_z < 1.5f && r.min_z > -0.1f, "cola forte: cai e para no chão (z médio %.3f, mín. %.3f)", r.mean_z, r.min_z);
    CHECK(r.broken == 0 && r.spread < 0.05f, "cola forte: nada quebra (%d de %d, desvio %.4f)", r.broken, r.glues, r.spread);
    // weak glue: the landing breaks it and the pieces scatter
    solver_drop(0.5f, false, 60, 0, &r);
    CHECK(r.broken > r.glues / 4 && r.spread > 0.05f, "cola fraca: quebra no impacto (%d de %d, desvio %.3f)", r.broken,
          r.glues, r.spread);
    CHECK(r.min_z > -0.2f, "cola fraca: as peças ficam sobre o chão (mín. %.3f)", r.min_z);
    // asleep until hit, a heavy ball thrown at its side: the pieces it touches wake up and are knocked off
    solver_drop(2e4f, true, 14, 1, &r); // before the cube lands
    CHECK(r.active > 0 && r.moved > 0 && r.broken > 0 && r.broken < r.glues,
          "bola acorda e quebra parte da cola (%d ativas de %d, %d moveram, %d de %d colas)", r.active, r.pieces, r.moved,
          r.broken, r.glues);
    // dynamic fracture: the whole cube falls and the landing swaps the pieces in
    solver_drop(0.5f, false, 60, 2, &r);
    CHECK(r.swapped && r.mean_z < 1.5f && r.min_z > -0.2f, "fratura dinâmica: troca ao cair (troca %d, z médio %.3f, mín. %.3f)",
          r.swapped, r.mean_z, r.min_z);
    // a heavy ball falling on a tree (plants have no rigid body: the hit is the ball's bounds on the trunk/branches)
    for (int beside = 0; beside < 2; beside++) {
        Scene s;
        scene_init_empty(&s);
        solver_ground(&s);
        FoliageGen g;
        FoliagePhys ph;
        foliage_gen_defaults(&g, PLANT_TREE);
        foliage_phys_defaults(&ph, PLANT_TREE);
        ph.hit_impulse = 40.0f;
        int tree = foliage_add_plant(&s, &g, &ph, v3(0, 0, 0));
        int ball = scene_add_uv_sphere(&s, 16, 8, 0.4f, v3(beside ? 5.0f : 0.0f, 0, g.height + 3.0f));
        rigid_body_defaults(&s.objects[ball].rigid, RB_ACTIVE);
        s.objects[ball].rigid.shape = RB_SHAPE_SPHERE;
        s.objects[ball].rigid.mass = 300.0f;
        for (int f = 1; f <= 36; f++) destr_eval(&s, f);
        FoliageStats st;
        foliage_stats(&s, foliage_find(&s, tree), &st);
        if (beside) CHECK(st.broken == 0, "bola ao lado da árvore: nada quebra (%d)", st.broken);
        else CHECK(st.broken > 0 && st.falling_leaves > 0, "bola cai na árvore: galhos soltos (%d) e folhas caindo (%d)", st.broken,
                   st.falling_leaves);
        destr_free_meshes(&s);
        scene_clear(&s);
    }
}

static void test_bricks(void) {
    printf("-- destruição: parede de tijolos\n");
    Scene s;
    scene_init_empty(&s);
    DestrGlue gl;
    destr_glue_defaults(&gl);
    gl.anchor_height = 0.05f;
    int d = destruction_add_bricks(&s, v3(0, 0, 0), 2.0f, 1.04f, 0.2f, 0.4f, 0.13f, &gl);
    const Destructible* t = destruction_get(&s, d);
    CHECK(d >= 0 && t, "parede criada");
    if (!t) {
        scene_clear(&s);
        return;
    }
    // 8 rows of 5 bricks, every other row with two half bricks: 8 * 5 + 4 = 44
    CHECK(t->piece_count == 44, "44 tijolos (%d)", t->piece_count);
    // glue: 4 or 5 per row beside + the overlaps above
    CHECK(t->glue_count > t->piece_count && t->glue_count < t->piece_count * 3, "%d colas", t->glue_count);
    float area = 0;
    for (int g = 0; g < t->glue_count; g++) area += t->glues[g].area;
    // beside: 8 rows x (4 or 5 joints) x h x t; above: 7 x 2 m x t
    float expect = (4 * 4 + 4 * 5) * 0.13f * 0.2f + 7 * 2.0f * 0.2f;
    CHECK(fabsf(area - expect) < 1e-3f, "área de contato %.4f (esperada %.4f)", area, expect);
    int anchors = 0;
    for (int k = 0; k < t->piece_count; k++) anchors += t->pieces[k].anchor;
    CHECK(anchors == 5, "a fileira de baixo ancorada (%d)", anchors);
    double vol = 0;
    for (int k = 0; k < t->piece_count; k++) vol += t->pieces[k].volume;
    CHECK(fabs(vol - 2.0 * 1.04 * 0.2) < 1e-4, "volume dos tijolos %.4f", vol);
    scene_clear(&s);
}

// The Real-Time view with objects imported and deleted again and again (auditoria de crashes, correção 3): the same
// OBJ of 8 objects imported into a heavy scene (~0.7 M triangles) and deleted, 6 times. Each sync is timed on the
// calling thread (the main thread in the app) and the conversions counted; a deleted object's room (its triangles,
// clusters, level and instance) must be taken again by the next import, so nothing converts the whole scene.
// `tlender_tests rtchurn` (or TLENDER_RT_DYN=churn tlender_tests realtime). Included by test_core.c after test_realtime.c.

// An OBJ of nobj grids side x side vertices each ("o churn_<k>"), mtl: with a material per object (usemtl + .mtl).
static bool churn_write_obj(const char* path, const char* prefix, int nobj, int side, bool mtl) {
    FILE* f = fopen(path, "wb");
    if (!f) return false;
    if (mtl) {
        char mp[512];
        snprintf(mp, sizeof mp, "%s", path);
        char* dot = strrchr(mp, '.');
        if (dot) strcpy(dot, ".mtl");
        FILE* m = fopen(mp, "wb");
        if (m) {
            for (int k = 0; k < nobj; k++) fprintf(m, "newmtl churn_mat_%d\nKd %.2f 0.5 0.3\n\n", k, 0.1 + 0.1 * k);
            fclose(m);
        }
        const char* base = strrchr(mp, '\\');
        const char* base2 = strrchr(mp, '/');
        if (base2 > base) base = base2;
        fprintf(f, "mtllib %s\n", base ? base + 1 : mp);
    }
    int vbase = 1;
    for (int k = 0; k < nobj; k++) {
        fprintf(f, "o %s_%d\n", prefix, k);
        float ox = -6.0f + 1.6f * (float)k;
        for (int y = 0; y < side; y++)
            for (int x = 0; x < side; x++)
                fprintf(f, "v %.4f %.4f %.4f\n", ox + 1.2f * (float)x / (float)(side - 1), -3.0f + 1.2f * (float)y / (float)(side - 1),
                        1.5f + 0.1f * sinf((float)(x + y) * 0.3f));
        if (mtl) fprintf(f, "usemtl churn_mat_%d\n", k);
        for (int y = 0; y + 1 < side; y++)
            for (int x = 0; x + 1 < side; x++) {
                int a = vbase + y * side + x;
                fprintf(f, "f %d %d %d %d\n", a, a + 1, a + side + 1, a + side);
            }
        vbase += side * side;
    }
    fclose(f);
    return true;
}

typedef struct ChurnStats {
    double worst_ms, worst_import_ms, worst_delete_ms, sum_ms;
    int syncs, rebuilt_import, rebuilt_delete, imported, failed;
    double mem0, mem1;
} ChurnStats;

static double churn_sync(RtView* v, Scene* s, RenderCamera* cam, RtFrameParams* fp, ChurnStats* cs, bool* rebuilt) {
    char err[256] = "";
    RtSyncInfo si;
    memset(&si, 0, sizeof si);
    double t0 = tl_time_seconds();
    bool ok = rt_view_sync(v, s, cam, &si, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    if (!ok) {
        printf("  sync: %s\n", err);
        cs->failed++;
    }
    ok = ok && rt_view_frame(v, fp);
    if (!ok) cs->failed++;
    cs->worst_ms = fmax(cs->worst_ms, ms);
    cs->sum_ms += ms;
    cs->syncs++;
    *rebuilt = si.rebuilt;
    return ms;
}

// The heavy scene: a floor and 120 spheres of 64 x 48 (~0.74 M triangles), a light and a camera.
static void churn_scene(Scene* s) {
    scene_init_empty(s);
    int plane = scene_add_primitive(s, PRIM_PLANE, v3(0, 0, 0));
    s->objects[plane].scale = v3(30, 30, 1);
    for (int i = 0; i < 10; i++)
        for (int j = 0; j < 12; j++) {
            int o = scene_add_uv_sphere(s, 64, 48, 0.8f, v3((i - 4.5f) * 2.0f, (j - 5.5f) * 2.0f + 6.0f, 0.8f));
            s->objects[o].color[0] = 0.2f + 0.06f * i, s->objects[o].color[1] = 0.3f + 0.04f * j, s->objects[o].color[2] = 0.5f;
        }
    int li = scene_add_light(s, v3(3.0f, -5.0f, 10.0f));
    s->objects[li].light_power_w = 5000.0f;
    add_camera(s, v3(0, -20.0f, 9.0f), v3(TL_DEG2RAD(68.0f), 0, 0), 30.0f);
    s->render.res_x = 160, s->render.res_y = 90, s->render.res_percent = 100;
    s->render.engine = RENDER_ENGINE_REALTIME;
    s->render.rt.bloom = 0;
    s->render.view_transform = VIEW_STANDARD;
    scene_evaluate(s, -1);
}

// rounds imports and deletes of the OBJ at path, the way the app does them (app_delete_selected frees the meshes).
static void churn_run(RtView* v, Scene* s, RenderCamera* cam, RtFrameParams* fp, const char* path, int rounds, ChurnStats* cs) {
    char err[256] = "";
    for (int r = 0; r < rounds; r++) {
        int n0 = s->object_count;
        IoImportOptions io;
        io_import_options_default(&io);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        if (!obj_import_file(s, path, &io, &rep, err, sizeof err)) {
            printf("  importar: %s\n", err);
            cs->failed++;
            return;
        }
        cs->imported += s->object_count - n0;
        scene_evaluate(s, -1);
        bool rb = false;
        double ms = churn_sync(v, s, cam, fp, cs, &rb);
        cs->worst_import_ms = fmax(cs->worst_import_ms, ms);
        cs->rebuilt_import += rb;
        for (int i = 0; i < s->object_count; i++) s->objects[i].selected = i >= n0;
        int count = scene_selected_count(s);
        int* freed = malloc(sizeof(int) * (size_t)(count > 0 ? count : 1));
        int nf = freed ? scene_delete_selected(s, freed, count) : 0;
        for (int i = 0; i < nf; i++) mesh_free(&s->meshes[freed[i]]);
        free(freed);
        scene_evaluate(s, -1);
        ms = churn_sync(v, s, cam, fp, cs, &rb);
        cs->worst_delete_ms = fmax(cs->worst_delete_ms, ms);
        cs->rebuilt_delete += rb;
    }
}

static void test_rt_churn(void) {
    printf("-- Vista em tempo real: importar e apagar várias vezes (correção 3) --\n");
    static Scene s;
    churn_scene(&s);
    char dir[400], obj[512], objm[512], objr[512];
    const char* tmp = getenv("TEMP");
    snprintf(dir, sizeof dir, "%s", tmp ? tmp : ".");
    snprintf(obj, sizeof obj, "%s/tlender_rtchurn.obj", dir);
    snprintf(objm, sizeof objm, "%s/tlender_rtchurn_mtl.obj", dir);
    snprintf(objr, sizeof objr, "%s/tlender_rtchurn_outro.obj", dir);
    bool files = churn_write_obj(obj, "churn", 8, 71, false) && churn_write_obj(objm, "churn_m", 8, 71, true) &&
                 churn_write_obj(objr, "outro", 8, 71, false); // 8 x 5041 vertices
    CHECK(files, "rt churn: OBJ de teste gravado (%s)", obj);
    if (!files) {
        scene_clear(&s);
        return;
    }
    RenderCamera cam;
    RtFrameParams fp;
    double t0 = tl_time_seconds();
    RtView* v = rt_test_view(&s, &cam, 160, 90, &fp);
    double conv_ms = (tl_time_seconds() - t0) * 1000.0;
    CHECK(v != NULL, "rt churn: cena pesada convertida");
    if (!v) {
        scene_clear(&s);
        return;
    }
    RtStats st;
    rt_view_stats(v, &st);
    printf("  cena: %d objetos, %u triângulos, conversão inteira %.0f ms\n", s.object_count, st.triangles, conv_ms);
    for (int i = 0; i < 3; i++) rt_view_frame(v, &fp);
    int conv0 = st.conversions;
    ChurnStats cs;
    memset(&cs, 0, sizeof cs);
    cs.mem0 = tl_process_memory_mb();
    churn_run(v, &s, &cam, &fp, obj, 6, &cs);
    cs.mem1 = tl_process_memory_mb();
    rt_view_stats(v, &st);
    int conversions = st.conversions - conv0;
    printf("  sem material: 6 x (importar 8 objetos de 5041 vértices + apagar): %d conversões (importar %d, apagar %d), pior "
           "sync %.0f ms (importar %.0f, apagar %.0f), média %.1f ms, memória %.0f -> %.0f MB\n",
           conversions, cs.rebuilt_import, cs.rebuilt_delete, cs.worst_ms, cs.worst_import_ms, cs.worst_delete_ms,
           cs.syncs ? cs.sum_ms / cs.syncs : 0.0, cs.mem0, cs.mem1);
    CHECK(cs.failed == 0 && cs.imported == 48, "rt churn: importou e sincronizou tudo (%d objetos, %d falhas)", cs.imported, cs.failed);
    CHECK(conversions == 0, "rt churn: importar e apagar 6 vezes não converte a cena inteira (%d conversões)", conversions);
    CHECK(cs.worst_ms < 100.0, "rt churn: nenhuma sync passa de 100 ms na thread que chama (pior %.0f ms)", cs.worst_ms);
    // the same shapes under other names: they take the deleted objects' rooms too
    ChurnStats cr;
    memset(&cr, 0, sizeof cr);
    conv0 = st.conversions;
    churn_run(v, &s, &cam, &fp, objr, 3, &cr);
    rt_view_stats(v, &st);
    printf("  outros nomes: 3 x (importar + apagar): %d conversões, pior sync %.0f ms\n", st.conversions - conv0, cr.worst_ms);
    CHECK(cr.failed == 0 && st.conversions == conv0, "rt churn: com outros nomes também reaproveita o lugar (%d conversões)",
          st.conversions - conv0);
    // the last import kept: as the scene converted again
    {
        int n0 = s.object_count;
        char err[256] = "";
        IoImportOptions io;
        io_import_options_default(&io);
        IoReport rep;
        memset(&rep, 0, sizeof rep);
        bool ok = obj_import_file(&s, obj, &io, &rep, err, sizeof err) && s.object_count == n0 + 8;
        scene_evaluate(&s, -1);
        RtSyncInfo si;
        ok = ok && rt_view_sync(v, &s, &cam, &si, err, sizeof err);
        double be = ok ? rt_vs_fresh(v, &s, &cam, &fp, 24, "churn") : 1.0;
        printf("  importado de novo e mantido: reconvertido %d, contra a cena convertida de novo blocos %.1f%%\n", si.rebuilt, be * 100.0);
        CHECK(ok && be < 0.04, "rt churn: os objetos no lugar reaproveitado batem com a cena convertida de novo (blocos %.1f%%)",
              be * 100.0);
    }
    // with materials (usemtl): each import adds materials, which converts the scene (the structure changed); measured
    ChurnStats cm;
    memset(&cm, 0, sizeof cm);
    rt_view_stats(v, &st);
    conv0 = st.conversions;
    churn_run(v, &s, &cam, &fp, objm, 2, &cm);
    rt_view_stats(v, &st);
    printf("  com material: 2 x (importar + apagar): %d conversões, pior sync %.0f ms (importar %.0f, apagar %.0f), %d materiais "
           "na cena\n",
           st.conversions - conv0, cm.worst_ms, cm.worst_import_ms, cm.worst_delete_ms, s.material_count);
    CHECK(cm.failed == 0, "rt churn: com material, importou e sincronizou (%d falhas)", cm.failed);
    rt_view_free(v);
    scene_clear(&s);
    remove(obj);
    remove(objm);
    remove(objr);
    char mp[512];
    snprintf(mp, sizeof mp, "%s/tlender_rtchurn_mtl.mtl", dir);
    remove(mp);
}

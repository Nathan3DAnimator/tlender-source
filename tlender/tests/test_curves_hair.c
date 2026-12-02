// Blender's new hair (Curves objects with the procedural hair node groups) against Blender, curve by curve (included by
// test_core.c).
//   tlender_tests curves-hair                     the generated files of every Blender version (tests/data/curves_hair)
//   tlender_tests curves-hair-cmp <blend> <txt>   any file against tools/curves_hair_ref.py's dump
#include "hair_bnodes.h"
#include "hair_psys.h"

typedef struct CurvesCmp {
    char name[160];
    int curves, points, bad;
    float worst;
    int worst_curve, worst_point;
} CurvesCmp;

static bool curves_cmp_system(const Scene* s, const Hair* h, int surface, FILE* f, const char* header, CurvesCmp* r) {
    char obj[128], mode[16];
    int count = 0;
    if (sscanf(header, "curves %127s %15s count %d", obj, mode, &count) != 3) return false;
    bool render = strcmp(mode, "render") == 0;
    const Mesh* m = &s->meshes[s->objects[surface].mesh];
    HairPsysStrands st;
    bool ok = h->bnodes && hair_bnodes_build(h->bnodes, h, m, render, &st);
    memset(r, 0, sizeof *r);
    snprintf(r->name, sizeof r->name, "%s %s", obj, mode);
    r->worst_curve = r->worst_point = -1;
    if (!ok || st.count != (uint32_t)count) r->bad++;
    mat4 ts = mat4_identity();
    if (h->bnodes) memcpy(ts.m, h->bnodes->to_surface, sizeof ts.m);
    static char line[1 << 16];
    const char* dbg = getenv("TL_CURVES_DEBUG");
    for (;;) {
        long pos = ftell(f);
        if (!fgets(line, sizeof line, f)) break;
        int i = 0, n = 0, used = 0;
        if (sscanf(line, "s %d %d%n", &i, &n, &used) != 2) {
            fseek(f, pos, SEEK_SET);
            break;
        }
        r->curves++;
        if (!ok || i < 0 || (uint32_t)i >= st.count) {
            r->bad++;
            continue;
        }
        if (st.n[i] != n) r->bad++;
        const char* q = line + used;
        for (int k = 0; k < n; k++) {
            float x, y, z;
            int u = 0;
            if (sscanf(q, " %f %f %f%n", &x, &y, &z, &u) != 3) break;
            q += u;
            if (k >= st.points) break;
            vec3 b = mat4_mul_point(ts, v3(x, y, z));
            float d = v3_len(v3_sub(st.pts[(size_t)i * st.points + k], b));
            r->points++;
            if (d > r->worst) r->worst = d, r->worst_curve = i, r->worst_point = k;
            if (dbg && strstr(r->name, dbg) && ((k == 0 && d > 1e-5f) || (getenv("TL_CURVES_ONE") && atoi(getenv("TL_CURVES_ONE")) == i)))
                printf("    curva %d ponto %d (%d pontos, tlender %d): blender %.5f %.5f %.5f tlender %.5f %.5f %.5f (%.3g)\n", i, k, n, st.n[i],
                       b.x, b.y, b.z, st.pts[(size_t)i * st.points + k].x, st.pts[(size_t)i * st.points + k].y,
                       st.pts[(size_t)i * st.points + k].z, d);
        }
    }
    if (dbg && strstr(r->name, dbg)) printf("    %s: blender %d curvas, tlender %u\n", r->name, count, ok ? st.count : 0);
    if (ok) hair_psys_strands_free(&st);
    return true;
}

static float curves_cmp_file(const char* bpath, const char* tpath, bool verbose, int* systems, float limit) {
    *systems = 0;
    FILE* f = fopen(tpath, "rb");
    if (!f) {
        printf("  sem referência %s\n", tpath);
        return 1e9f;
    }
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    if (!blend_import_file(&s, bpath, &opt, &imp, err, sizeof err)) {
        printf("  importar %s: %s\n", bpath, err);
        fclose(f);
        return 1e9f;
    }
    float worst = 0.0f;
    static char line[1 << 16];
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "curves ", 7) != 0) continue;
        char obj[128];
        if (sscanf(line, "curves %127s", obj) != 1) continue;
        int oi = bi_find_object(&s, obj);
        const Hair* h = oi >= 0 ? object_hair_c(&s, &s.objects[oi]) : NULL;
        int surface = h ? hair_surface_object(&s, h) : -1;
        if (!h || surface < 0) {
            printf("  %s: sem hair importado\n", obj);
            worst = 1e9f;
            continue;
        }
        CurvesCmp r;
        if (!curves_cmp_system(&s, h, surface, f, line, &r)) continue;
        (*systems)++;
        float w = r.bad ? 1e9f : r.worst;
        if (w > worst) worst = w;
        if (verbose || w > limit)
            printf("  %-28s curvas %5d pontos %6d pior %.3g m (curva %d ponto %d) erradas %d%s\n", r.name, r.curves, r.points,
                   r.worst, r.worst_curve, r.worst_point, r.bad, h->bnodes ? "" : " (sem o grupo do Blender)");
    }
    fclose(f);
    blend_import_free(&imp);
    scene_clear(&s);
    return worst;
}

static int curves_hair_cmp_cli(const char* blend, const char* txt) {
    int n = 0;
    float w = curves_cmp_file(blend, txt, true, &n, 0.0f);
    printf("%d avaliações, pior %.3g m\n", n, w);
    return 0;
}

// The imported group in the scene: the hair's strands are the group's (viewport: the viewport amount), and the .tlend
// line reads back the same.
static void test_curves_hair_scene(void) {
    char bpath[600];
    snprintf(bpath, sizeof bpath, "%s/tests/data/curves_hair/curves_v501.blend", TLENDER_SOURCE_DIR);
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    if (!blend_import_file(&s, bpath, &opt, &imp, err, sizeof err)) {
        CHECK(false, "curves-hair: importar v501 (%s)", err);
        return;
    }
    int oi = bi_find_object(&s, "C_viewport");
    Hair* h = oi >= 0 ? object_hair(&s, &s.objects[oi]) : NULL;
    int surface = h ? hair_surface_object(&s, h) : -1;
    CHECK(h && h->bnodes && surface >= 0 && hair_psys_active(h), "curves-hair: o Interpolate Hair Curves fica com o hair");
    if (h && surface >= 0) {
        const Mesh* m = &s.meshes[s.objects[surface].mesh];
        hair_runtime(h, m);
        HairPsysStrands v, r;
        bool okv = hair_bnodes_build(h->bnodes, h, m, false, &v), okr = hair_bnodes_build(h->bnodes, h, m, true, &r);
        uint32_t sv = 0, sr = 0;
        for (uint32_t i = 0; okv && i < v.count; i++) sv += v.n[i] > 1;
        for (uint32_t i = 0; okr && i < r.count; i++) sr += r.n[i] > 1;
        vec3* pts = NULL;
        uint32_t nv = hair_eval_strands(h, m, NULL, h->segments_view, true, false, &pts, NULL);
        free(pts);
        pts = NULL;
        uint32_t nr = hair_eval_strands(h, m, NULL, h->segments_render, false, true, &pts, NULL);
        free(pts);
        CHECK(okv && okr && nv == sv && nr == sr && nv < nr,
              "curves-hair: viewport com o Viewport Amount (%u fios) e render com tudo (%u)", nv, nr);
        if (okv) hair_psys_strands_free(&v);
        if (okr) hair_psys_strands_free(&r);
        FILE* f = fopen("tlender_test_curves_hair.txt", "w+");
        Hair back;
        bool read = false;
        if (f) {
            hair_write_text(f, h);
            fputs("fim\n", f);
            rewind(f);
            read = hair_read_text(f, &back);
            fclose(f);
            remove("tlender_test_curves_hair.txt");
        }
        CHECK(read && back.bnodes && back.bnodes->density == h->bnodes->density &&
                  back.bnodes->viewport_amount == h->bnodes->viewport_amount && back.bnodes->guide_count == h->bnodes->guide_count &&
                  back.bnodes->part_islands == h->bnodes->part_islands && back.bnodes->surface_relative == h->bnodes->surface_relative &&
                  memcmp(back.bnodes->to_surface, h->bnodes->to_surface, sizeof back.bnodes->to_surface) == 0,
              "curves-hair: o grupo volta igual pelas linhas do .tlend");
        if (read) hair_free(&back);
    }
    blend_import_free(&imp);
    scene_clear(&s);
}

static void test_curves_hair_all(void) {
    const char* versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    for (int vi = 0; vi < 6; vi++) {
        char bpath[600], tpath[600];
        snprintf(bpath, sizeof bpath, "%s/tests/data/curves_hair/curves_%s.blend", TLENDER_SOURCE_DIR, versions[vi]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/curves_hair/curves_%s.txt", TLENDER_SOURCE_DIR, versions[vi]);
        FILE* f = fopen(bpath, "rb");
        if (!f) continue;
        fclose(f);
        int n = 0;
        const float limit = 1e-4f; // measured: 6.8e-6 m at most (5.3), 1.3e-6 m before
        float w = curves_cmp_file(bpath, tpath, false, &n, limit);
        CHECK(n == 28 && w < limit, "curves-hair %s: %d avaliações (14 casos x viewport/render) curva a curva como o Blender (pior %.3g m)",
              versions[vi], n, w);
    }
    test_curves_hair_scene();
}

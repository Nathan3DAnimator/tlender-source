// Legacy hair particles of a .blend, strand by strand against Blender (included by test_core.c).
//   tlender_tests psys-hair                     the generated files of every Blender version (tests/data/psys_hair)
//   tlender_tests psys-hair-cmp <blend> <txt>   any file against tools/psys_hair_ref.py's dump (the user's)
//   tlender_tests fur-unedited                  systems the file keeps no particles of (tools/fur_unedited_ref.py)
// Each system is made with the settings Blender evaluated (the render dump is Blender's viewport evaluation with the
// render amount and steps) and every point of every parent and child compared in world space.
#include "blend_export.h"
#include "hair_psys.h"
#include "mod_ops.h"

static int g_psys_cmp_max_index = -1; // >= 0: only the strands before it are compared (the parents)

typedef struct PsysCmp {
    char name[160];
    int strands, points, bad_count;
    float worst, mean;
    int worst_strand, worst_point;
    float worst_parent; // over the parents only
    int over;           // strands with a point farther than 1e-4 m
} PsysCmp;

// Compares the strands of hair h (its surface's world matrix) with one dumped system; the reference lines follow the
// header in f. Returns false when the header doesn't fit.
static bool psys_cmp_system(const Scene* s, const Hair* h, int surface, FILE* f, const char* header, PsysCmp* r) {
    char obj[128], sys[128], mode[16];
    int np = 0, nc = 0, pts = 0; // pts: the dumped points per strand (the spiral's extra steps included)
    if (sscanf(header, "psys %127s %127s %15s parents %d children %d points %d", obj, sys, mode, &np, &nc, &pts) != 6) return false;
    bool render = strcmp(mode, "render") == 0;
    const HairPsys* p = h->psys;
    const Mesh* m = &s->meshes[s->objects[surface].mesh];
    mat4 w = object_matrix(&s->objects[surface]);
    HairPsysStrands st;
    // the dump evaluated the render amount and steps as the viewport's (Blender has no render evaluation from Python)
    bool ok = hair_psys_build(p, h, m, w, render ? p->ren_child_nbr : p->child_nbr, render ? p->ren_step : p->draw_step,
                              false, &st);
    memset(r, 0, sizeof *r);
    snprintf(r->name, sizeof r->name, "%s %s %s", obj, sys, mode);
    r->worst_strand = r->worst_point = -1;
    static char line[1 << 16];
    double sum = 0.0;
    if (ok && st.count != (uint32_t)(np + nc)) r->bad_count++;
    for (;;) {
        long pos = ftell(f);
        if (!fgets(line, sizeof line, f)) break;
        int i = 0, n = 0, used = 0;
        if (sscanf(line, "s %d %d%n", &i, &n, &used) != 2) {
            fseek(f, pos, SEEK_SET);
            break;
        }
        const char* q = line + used;
        if (g_psys_cmp_max_index >= 0 && i >= g_psys_cmp_max_index) continue;
        r->strands++;
        if (!ok || i < 0 || (uint32_t)i >= st.count) {
            r->bad_count++;
            continue;
        }
        int tn = st.n[i];
        if (i < np && !st.parents_drawn && n <= st.points) tn = n; // parents not drawn: their points anyway
        if (n == 1 && i >= np) { // hidden in Blender (segments -1)
            if (tn != 0) r->bad_count++;
            continue;
        }
        if (tn != n) r->bad_count++;
        float sworst = 0.0f;
        for (int k = 0; k < n; k++) {
            float x, y, z;
            int u = 0;
            if (sscanf(q, " %f %f %f%n", &x, &y, &z, &u) != 3) break;
            q += u;
            if (k >= st.points) break;
            vec3 tp = mat4_mul_point(w, st.pts[(size_t)i * st.points + k]);
            float d = v3_len(v3_sub(tp, v3(x, y, z)));
            sworst = fmaxf(sworst, d);
            if (i < np) r->worst_parent = fmaxf(r->worst_parent, d);
            sum += d;
            r->points++;
            if (d > r->worst) r->worst = d, r->worst_strand = i, r->worst_point = k;
            const char* dbg = getenv("TL_PSYS_DEBUG"); // "<system name part>[@strand]": roots that differ, or one strand
            if (dbg) {
                char want[128];
                snprintf(want, sizeof want, "%s", dbg);
                char* at = strchr(want, '@');
                int only = at ? atoi(at + 1) : -1;
                if (at) *at = '\0';
                if (strstr(r->name, want) && ((only < 0 && k == 0 && d > 1e-5f) || only == i))
                    printf("    fio %d ponto %d: blender %.5f %.5f %.5f tlender %.5f %.5f %.5f (%.3g)\n", i, k, x, y, z, tp.x,
                           tp.y, tp.z, d);
            }
        }
        if (sworst > 1e-4f) r->over++;
    }
    r->mean = r->points ? (float)(sum / r->points) : 0.0f;
    if (ok) hair_psys_strands_free(&st);
    return true;
}

// The strands of a system with the amount and steps of a mode: their count, mean world length and world bounds (the
// parents' points too, made when not drawn, as tools/fur_unedited_ref.py's stat line)
static bool psys_stats(const Scene* s, const Hair* h, int surface, bool render, int sample, int* count, float* mean,
                       float lo[3], float hi[3]) {
    const HairPsys* p = h->psys;
    HairPsysStrands st;
    mat4 w = object_matrix(&s->objects[surface]);
    if (!hair_psys_build(p, h, &s->meshes[s->objects[surface].mesh], w, render ? p->ren_child_nbr : p->child_nbr,
                         render ? p->ren_step : p->draw_step, false, &st))
        return false;
    for (int a = 0; a < 3; a++) lo[a] = INFINITY, hi[a] = -INFINITY;
    double tot = 0.0;
    uint32_t kept = 0;
    if (sample < 1) sample = 1;
    for (uint32_t i = 0; i < st.count; i++) {
        if (i >= st.parents && (i - st.parents) % (uint32_t)sample) continue;
        kept++;
        int n = i < st.parents ? st.points : st.n[i];
        vec3 prev = v3(0, 0, 0);
        for (int k = 0; k < n; k++) {
            vec3 q = mat4_mul_point(w, st.pts[(size_t)i * st.points + k]);
            if (k) tot += v3_len(v3_sub(q, prev));
            prev = q;
            float c[3] = { q.x, q.y, q.z };
            for (int a = 0; a < 3; a++) lo[a] = fminf(lo[a], c[a]), hi[a] = fmaxf(hi[a], c[a]);
        }
    }
    *count = (int)st.count;
    *mean = kept ? (float)(tot / kept) : 0.0f;
    hair_psys_strands_free(&st);
    return true;
}

// The stats line after a system's strands: strands, mean length, bounding box
static bool fur_stat_line(FILE* f, int* count, float* mean, float lo[3], float hi[3], int* sample) {
    static char line[1024];
    long pos = ftell(f);
    char obj[128], mode[16];
    if (!fgets(line, sizeof line, f) ||
        sscanf(line, "stat %127s %15s %d %f %f %f %f %f %f %f %d", obj, mode, count, mean, &lo[0], &lo[1], &lo[2], &hi[0],
               &hi[1], &hi[2], sample) != 11) {
        fseek(f, pos, SEEK_SET);
        return false;
    }
    return true;
}

// All systems of a file against its dump; returns the worst distance (1e9 when something didn't compare).
static float psys_cmp_file(const char* bpath, const char* tpath, bool verbose, int* systems, float limit) {
    *systems = 0;
    FILE* f = fopen(tpath, "rb"); // binary: ftell/fseek in text mode go wrong on LF files (MSVC)
    if (!f) {
        printf("  sem referÃªncia %s\n", tpath);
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
        if (strncmp(line, "psys ", 5) != 0) continue;
        char obj[128];
        if (sscanf(line, "psys %127s", obj) != 1) continue;
        // the hair whose surface is obj (one system per emitter in the generated files; else the first by name)
        const Hair* h = NULL;
        int surface = -1;
        for (int i = 0; i < s.object_count && !h; i++) {
            const Object* o = &s.objects[i];
            const Hair* hh = o->type == OBJ_HAIR ? object_hair_c(&s, o) : NULL;
            if (!hh || !hh->psys) continue;
            char sname[128];
            snprintf(sname, sizeof sname, "%s", hh->surface);
            for (char* c = sname; *c; c++)
                if (*c == ' ') *c = '_';
            if (strcmp(sname, obj) == 0) h = hh, surface = hair_surface_object(&s, hh);
        }
        if (!h || surface < 0) {
            printf("  %s: sem hair importado\n", obj);
            worst = 1e9f;
            continue;
        }
        PsysCmp r;
        if (!psys_cmp_system(&s, h, surface, f, line, &r)) continue;
        (*systems)++;
        float w = r.bad_count ? 1e9f : r.worst;
        if (w > worst) worst = w;
        if (verbose || w > limit)
            printf("  %-34s fios %5d pontos %6d pior %.3g m (fio %d ponto %d) mÃ©dia %.2g contagens erradas %d; pais %.3g m, "
                   "%d fios fora\n", r.name, r.strands, r.points, r.worst, r.worst_strand, r.worst_point, r.mean, r.bad_count,
                   r.worst_parent, r.over);
        int bc = 0, tc = 0, sample = 1;
        float bmean = 0.0f, blo[3], bhi[3], tmean = 0.0f, tlo[3], thi[3];
        if (fur_stat_line(f, &bc, &bmean, blo, bhi, &sample) && verbose &&
            psys_stats(&s, h, surface, strstr(r.name, " render") != NULL, sample, &tc, &tmean, tlo, thi)) {
            float box = 0.0f;
            for (int a = 0; a < 3; a++) box = fmaxf(box, fmaxf(fabsf(tlo[a] - blo[a]), fabsf(thi[a] - bhi[a])));
            printf("    fios %d (Blender %d), comprimento médio %.4g m (Blender %.4g), caixa a %.3g m\n", tc, bc, tmean,
                   bmean, box);
        }
    }
    fclose(f);
    blend_import_free(&imp);
    scene_clear(&s);
    return worst;
}

static int psys_hair_cmp_cli(const char* blend, const char* txt) {
    int n = 0;
    float w = psys_cmp_file(blend, txt, true, &n, 0.0f);
    printf("%d sistemas, pior %.3g m\n", n, w);
    return 0;
}

// The imported system in the scene: the hair's strands are the system's (viewport and render), Cycles' radius, the
// .tlend lines read back the same.
static void test_psys_hair_scene(void) {
    char bpath[600];
    snprintf(bpath, sizeof bpath, "%s/tests/data/psys_hair/psys_v400.blend", TLENDER_SOURCE_DIR);
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    bool ok = blend_import_file(&s, bpath, &opt, &imp, err, sizeof err);
    CHECK(ok, "psys-hair: importar v400 (%s)", err);
    if (!ok) return;
    Hair* h = NULL;
    int surface = -1;
    for (int i = 0; i < s.object_count && !h; i++)
        if (s.objects[i].type == OBJ_HAIR) {
            Hair* hh = object_hair(&s, &s.objects[i]);
            if (hh && hh->psys && strcmp(hh->surface, "E_bonnie") == 0) h = hh, surface = hair_surface_object(&s, hh);
        }
    CHECK(h && surface >= 0 && hair_psys_active(h), "psys-hair: o sistema do caso bonnie vira hair com as partículas do Blender");
    if (!h || surface < 0) {
        blend_import_free(&imp);
        scene_clear(&s);
        return;
    }
    const Mesh* m = &s.meshes[s.objects[surface].mesh];
    hair_runtime(h, m);
    const HairPsys* p = h->psys;
    vec3* pts = NULL;
    float* rad = NULL;
    uint32_t nv = hair_eval_strands(h, m, NULL, h->segments_view, true, false, &pts, NULL);
    free(pts);
    pts = NULL;
    uint32_t nr = hair_eval_strands(h, m, NULL, h->segments_render, false, true, &pts, &rad);
    CHECK(nv == 24u * (uint32_t)p->child_nbr && nr == 24u * (uint32_t)p->ren_child_nbr,
          "psys-hair: fios da viewport (%u, quantidade de exibição) e do render (%u, quantidade de render)", nv, nr);
    HairPsysStrands st;
    mat4 w;
    memcpy(w.m, p->world, sizeof w.m);
    bool built = hair_psys_build(p, h, m, w, p->ren_child_nbr, p->ren_step, true, &st);
    float worst = 0.0f, rworst = 0.0f;
    int np = h->segments_render + 1;
    for (uint32_t i = 0; built && pts && i < nr; i++)
        for (int k = 0; k < np && k < st.points; k++) {
            worst = fmaxf(worst, v3_len(v3_sub(pts[(size_t)i * np + k], st.pts[(size_t)(st.parents + i) * st.points + k])));
        }
    if (rad && nr) {
        float r0 = p->rad_scale * 0.5f * p->rad_root, r1 = (p->flag & HPSYS_CLOSE_TIP) ? 0.0f : p->rad_scale * 0.5f * p->rad_tip;
        rworst = fmaxf(fabsf(rad[0] - r0), fabsf(rad[np - 1] - r1));
        // the middle by Cycles' shape: radius = (1 - t)^(1 / (1 - shape)) (root - tip) + tip at the arc-length fraction t
        rworst = fmaxf(rworst, rad[np / 2] > r0 || rad[np / 2] < p->rad_scale * 0.5f * p->rad_tip ? 1.0f : 0.0f);
    }
    CHECK(built && worst < 1e-6f, "psys-hair: os fios do render do hair são os do sistema (%.2g m)", worst);
    CHECK(rad && rworst < 1e-7f, "psys-hair: raio do Cycles na raiz e na ponta (%.2g)", rworst);
    if (built) hair_psys_strands_free(&st);
    free(pts);
    free(rad);
    // .tlend lines and back
    char tmp[600];
    snprintf(tmp, sizeof tmp, "tlender_test_psys_hair.txt");
    FILE* f = fopen(tmp, "w+");
    Hair back;
    bool read = false;
    if (f) {
        hair_write_text(f, h);
        fputs("fim\n", f);
        rewind(f);
        read = hair_read_text(f, &back);
        fclose(f);
        remove(tmp);
    }
    bool same = read && back.psys && back.psys->parent_count == p->parent_count && back.psys->clumpfac == p->clumpfac &&
                back.psys->rough2 == p->rough2 && back.psys->shape == p->shape && back.psys->child_nbr == p->child_nbr &&
                memcmp(back.psys->world, p->world, sizeof p->world) == 0 &&
                memcmp(back.psys->pa, p->pa, sizeof *p->pa * p->parent_count) == 0;
    CHECK(same, "psys-hair: o sistema volta igual pelas linhas do .tlend");
    if (read) hair_free(&back);
    // a copy keeps it; adding a guide falls back to the Tlender children
    Hair cp;
    bool copied = hair_copy(&cp, h);
    CHECK(copied && cp.psys && cp.psys != h->psys && hair_psys_active(&cp), "psys-hair: copiar o hair copia o sistema");
    if (copied) {
        vec3 g2[2] = { v3(0, 0, 0), v3(0, 0, 0.1f) };
        float b[2] = { 0, 0 }, uv[2] = { 0, 0 };
        guides_add(&cp.guides, g2, 2, 0, b, uv);
        CHECK(!hair_psys_active(&cp) && !hair_cpu_strands(&cp), "psys-hair: com uma guia a mais o hair volta aos filhos do Tlender");
        hair_free(&cp);
    }
    blend_import_free(&imp);
    scene_clear(&s);
}

// Import a file and export it for a Blender version (the hair as particle systems): for checking the export in Blender
// (tools/psys_hair_ref.py dump of the result against the original's).
static int psys_hair_export_cli(const char* in, const char* out, int version) {
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    if (!blend_import_file(&s, in, &opt, &imp, err, sizeof err)) {
        printf("importar: %s\n", err);
        return 1;
    }
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    if (version) eo.target_version = version;
    BlendExportReport rep;
    bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    printf("%s: %s, %d sistemas de hair%s%s\n", out, ok ? "exportado" : err, rep.hair_systems, rep.warnings[0] ? "\n" : "",
           rep.warnings);
    blend_import_free(&imp);
    scene_clear(&s);
    return ok ? 0 : 1;
}

// The generated file exported for every target and imported back: the strands still Blender's, point by point.
static void test_psys_hair_export(void) {
    char bpath[600], tpath[600];
    snprintf(bpath, sizeof bpath, "%s/tests/data/psys_hair/psys_v400.blend", TLENDER_SOURCE_DIR);
    snprintf(tpath, sizeof tpath, "%s/tests/data/psys_hair/psys_v400.txt", TLENDER_SOURCE_DIR);
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    if (!blend_import_file(&s, bpath, &opt, &imp, err, sizeof err)) {
        CHECK(false, "psys-hair export: importar (%s)", err);
        return;
    }
    int hairs = 0;
    for (int i = 0; i < s.object_count; i++) hairs += s.objects[i].type == OBJ_HAIR;
    for (int t = 0; t < blend_export_target_count(); t++) {
        const BlendTarget* tg = blend_export_target(t);
        char out[64];
        snprintf(out, sizeof out, "tlender_test_psys_export_%d.blend", tg->version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = tg->version;
        BlendExportReport rep;
        bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
        CHECK(ok && rep.hair_systems == hairs, "psys-hair export %d: %d hairs viram sistemas de partículas (%d; %s)", tg->version,
              hairs, rep.hair_systems, ok ? "" : err);
        if (!ok) continue;
        int n = 0;
        float w = psys_cmp_file(out, tpath, false, &n, 1e-4f);
        CHECK(n == 2 * hairs && w < 1e-4f, "psys-hair export %d: de volta fio a fio como o Blender (%d sistemas, pior %.3g m)",
              tg->version, n, w);
        remove(out);
    }
    blend_import_free(&imp);
    scene_clear(&s);
}

// A Tlender hair (Add > Hair > Fur, a clump modifier) exported: a Hair particle system whose parents are the guides
// (their roots and keys back the same), its children Interpolated with the count and steps converted.
static void test_psys_hair_export_native(void) {
    static Scene s;
    scene_init_empty(&s);
    int sp = scene_add_uv_sphere(&s, 16, 8, 1.0f, v3(0.5f, 0, 0));
    int ho = sp >= 0 ? scene_add_hair(&s, sp, HAIR_PRESET_FUR) : -1;
    Hair* h = ho >= 0 ? object_hair(&s, &s.objects[ho]) : NULL;
    CHECK(h && h->guides.count > 0, "psys-hair export nativo: Adicionar > Hair > Pelagem");
    if (!h) {
        scene_clear(&s);
        return;
    }
    HairMod* cm = hair_add_mod(h, HMOD_CLUMP);
    if (cm) cm->p[0] = 0.4f, cm->p[1] = 1.9f;
    h->segments_render = 8, h->segments_view = 4;
    h->dist_mode = HAIR_DIST_COUNT;
    h->count = (int)h->guides.count * 5;
    h->display_fraction = 0.4f;
    hair_changed(h);
    snprintf(s.objects[ho].name, sizeof s.objects[ho].name, "Pelagem");
    uint32_t guides = h->guides.count;
    vec3* before = malloc(sizeof(vec3) * h->guides.pt_count);
    if (before) memcpy(before, h->guides.pts, sizeof(vec3) * h->guides.pt_count);
    const char* out = "tlender_test_psys_native.blend";
    BlendExportOptions eo;
    blend_export_options_default(&eo);
    BlendExportReport rep;
    char err[256] = "";
    bool ok = blend_export_file(&s, out, &eo, &rep, err, sizeof err);
    CHECK(ok && rep.hair_systems == 1, "psys-hair export nativo: um sistema de partículas (%d; %s)", rep.hair_systems, err);
    static Scene b;
    scene_init_empty(&b);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    bool back = ok && blend_import_file(&b, out, &opt, &imp, err, sizeof err);
    CHECK(back, "psys-hair export nativo: importar de volta (%s)", err);
    if (back) {
        const Hair* bh = NULL;
        for (int i = 0; i < b.object_count && !bh; i++)
            if (b.objects[i].type == OBJ_HAIR) bh = object_hair_c(&b, &b.objects[i]);
        const HairPsys* p = bh ? bh->psys : NULL;
        float worst = 0.0f;
        if (bh && before && bh->guides.pt_count == h->guides.pt_count)
            for (uint32_t k = 0; k < bh->guides.pt_count; k++) worst = fmaxf(worst, v3_len(v3_sub(bh->guides.pts[k], before[k])));
        else
            worst = 1e9f;
        CHECK(bh && bh->guides.count == guides && worst < 1e-5f, "psys-hair export nativo: as guias voltam como pais (%u, pior %.2g m)",
              bh ? bh->guides.count : 0, worst);
        CHECK(p && p->childtype == HPSYS_CHILD_INTERPOLATED && p->ren_child_nbr == 5 && p->child_nbr == 2 && p->ren_step == 3 &&
                  p->draw_step == 2 && fabsf(p->clumpfac - 0.4f) < 1e-6f && fabsf(p->clumppow - 0.1f) < 1e-6f,
              "psys-hair export nativo: filhos, passos e clump convertidos (%d/%d, passos %d/%d, clump %g %g)", p ? p->child_nbr : -1,
              p ? p->ren_child_nbr : -1, p ? p->draw_step : -1, p ? p->ren_step : -1, p ? p->clumpfac : 0.0f, p ? p->clumppow : 0.0f);
        blend_import_free(&imp);
    }
    free(before);
    remove(out);
    scene_clear(&b);
    scene_clear(&s);
}

// ---------------------------------------------------------------------------------------------------------------------
// Unedited systems (fur): the file keeps no particles, Blender makes them when it evaluates
//   tlender_tests fur-unedited   tests/data/psys_hair/fur_unedited_vNNN (tools/fur_unedited_ref.py)
// ---------------------------------------------------------------------------------------------------------------------

static void test_fur_unedited_file(const char* ver) {
    char bpath[600], tpath[600];
    snprintf(bpath, sizeof bpath, "%s/tests/data/psys_hair/fur_unedited_%s.blend", TLENDER_SOURCE_DIR, ver);
    snprintf(tpath, sizeof tpath, "%s/tests/data/psys_hair/fur_unedited_%s.txt", TLENDER_SOURCE_DIR, ver);
    FILE* f = fopen(tpath, "rb");
    if (!f) return;
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    char err[256] = "";
    bool ok = blend_import_file(&s, bpath, &opt, &imp, err, sizeof err);
    CHECK(ok, "fur-unedited %s: importar (%s)", ver, err);
    if (!ok) {
        fclose(f);
        return;
    }
    int hairs = 0, made = 0;
    for (int i = 0; i < s.object_count; i++) {
        const Hair* h = s.objects[i].type == OBJ_HAIR ? object_hair_c(&s, &s.objects[i]) : NULL;
        if (!h) continue;
        hairs++;
        made += h->psys && h->psys->parent_count == 200 && h->guides.count == 200 && hair_psys_active(h);
    }
    CHECK(hairs == 9 && made == 9 && imp.approx_hair == 0,
          "fur-unedited %s: os 9 sistemas sem partículas no arquivo viram hair com os 200 pais do Blender (%d de %d, %d aproximados)",
          ver, made, hairs, imp.approx_hair);
    static char line[1 << 16];
    int exact = 0, systems = 0;
    float worst = 0.0f;
    while (fgets(line, sizeof line, f)) {
        if (strncmp(line, "psys ", 5) != 0) continue;
        char obj[128], mode[16];
        int np = 0, nc = 0, pts = 0;
        if (sscanf(line, "psys %127s %*s %15s parents %d children %d points %d", obj, mode, &np, &nc, &pts) != 5) continue;
        const Hair* h = NULL;
        int surface = -1;
        for (int i = 0; i < s.object_count && !h; i++) {
            const Hair* hh = s.objects[i].type == OBJ_HAIR ? object_hair_c(&s, &s.objects[i]) : NULL;
            if (hh && hh->psys && strcmp(hh->surface, obj) == 0) h = hh, surface = hair_surface_object(&s, hh);
        }
        if (!h || surface < 0) {
            CHECK(false, "fur-unedited %s: %s sem hair", ver, obj);
            continue;
        }
        systems++;
        bool sub = (h->psys->flag & HPSYS_SUBSURF) != 0;
        // without a Subdivision every strand is Blender's; with it the parents (their roots mapped onto the subdivided
        // mesh), while Blender distributes the children on the subdivided mesh's own faces (compared by their numbers)
        g_psys_cmp_max_index = sub ? np : -1;
        PsysCmp r;
        bool cmp = psys_cmp_system(&s, h, surface, f, line, &r);
        g_psys_cmp_max_index = -1;
        // measured: 3.8e-6 m at most, but one child of 800 may take the next face: its random position along the
        // faces' summed areas falls within a rounding of a boundary (the same child in 4.5 and 5.3, Blender's sums
        // differ between versions)
        const float limit = 1e-4f;
        if (cmp && !r.bad_count && r.worst_parent < limit && r.over <= 1) exact++;
        else printf("  %s: pior %.3g m (pais %.3g m), %d fios fora, contagens erradas %d\n", r.name, r.worst, r.worst_parent,
                    r.over, r.bad_count);
        if (cmp && r.over <= 1 && r.worst < limit && r.worst > worst) worst = r.worst;
        int bc = 0;
        float bmean = 0.0f, blo[3], bhi[3];
        int sample = 1;
        if (!fur_stat_line(f, &bc, &bmean, blo, bhi, &sample)) continue;
        // Tlender's strands with the same amount and steps: their count, mean length and bounds
        int tc = 0;
        float mean = 0.0f, lo[3], hi[3], box = 0.0f;
        if (!psys_stats(&s, h, surface, strcmp(mode, "render") == 0, sample, &tc, &mean, lo, hi)) continue;
        for (int a = 0; a < 3; a++) box = fmaxf(box, fmaxf(fabsf(lo[a] - blo[a]), fabsf(hi[a] - bhi[a])));
        CHECK(tc == bc && fabsf(mean - bmean) <= 0.03f * bmean + 1e-5f && box < (sub ? 0.01f : 1e-4f),
              "fur-unedited %s: %s %s: %d fios (Blender %d), comprimento médio %.4g m (%.4g), caixa a %.3g m", ver, obj, mode,
              tc, bc, mean, bmean, box);
    }
    fclose(f);
    CHECK(systems == 18 && exact == 18,
          "fur-unedited %s: 9 sistemas x viewport/render fio a fio como o Blender (os pais com o Subdivision antes; %d de %d, pior %.3g m)",
          ver, exact, systems, worst);
    // The Subdivision before the system: the roots of the render's strands on the subdivided mesh at its render level
    const Hair* hs = NULL;
    int surface = -1;
    for (int i = 0; i < s.object_count && !hs; i++) {
        const Hair* hh = s.objects[i].type == OBJ_HAIR ? object_hair_c(&s, &s.objects[i]) : NULL;
        if (hh && hh->psys && strcmp(hh->surface, "E_subsurf") == 0) hs = hh, surface = hair_surface_object(&s, hh);
    }
    if (hs && surface >= 0) {
        const HairPsys* p = hs->psys;
        const Mesh* m = &s.meshes[s.objects[surface].mesh];
        CHECK((p->flag & HPSYS_SUBSURF) && p->sub_levels == 1 && p->sub_render_levels == 2 && p->sub_limit,
              "fur-unedited %s: o Subdivision antes das partículas vem com os níveis (%d, %d)", ver, p->sub_levels,
              p->sub_render_levels);
        SubsurfSettings ss;
        memset(&ss, 0, sizeof ss);
        ss.levels = ss.render_levels = 2;
        ss.quality = 3;
        ss.limit_surface = true;
        Mesh sm;
        memset(&sm, 0, sizeof sm);
        HairPsysStrands st;
        mat4 w;
        memcpy(w.m, p->world, sizeof w.m);
        float far_ = 0.0f, base = 0.0f;
        if (mod_subsurf(m, &sm, &ss, 2, false) && hair_psys_build(p, hs, m, w, p->ren_child_nbr, p->ren_step, true, &st)) {
            for (uint32_t i = 0; i < st.count; i += 7) {
                vec3 r = st.pts[(size_t)i * st.points];
                uint32_t tri;
                float bary[2];
                if (hair_closest_on_mesh(&sm, r, &tri, bary)) far_ = fmaxf(far_, v3_len(v3_sub(hair_surface_point(&sm, tri, bary, NULL, NULL), r)));
                if (hair_closest_on_mesh(m, r, &tri, bary)) base = fmaxf(base, v3_len(v3_sub(hair_surface_point(m, tri, bary, NULL, NULL), r)));
            }
            hair_psys_strands_free(&st);
        }
        // (the strands sit on Blender's bilinear patch of each subdivided quad: 0.2 mm from its two triangles here)
        CHECK(far_ < 1e-3f && base > 1e-2f,
              "fur-unedited %s: no render as raízes ficam na malha subdividida no nível 2 (a %.2g m dela, %.2g m da malha base)", ver,
              far_, base);
        mesh_free(&sm);
        // the .tlend lines keep it
        FILE* t = fopen("tlender_test_fur_hpsys.txt", "w+b");
        if (t) {
            hair_psys_write_text(t, p);
            rewind(t);
            char first[512] = "";
            HairPsys* back = NULL;
            if (fgets(first, sizeof first, t)) {
                first[strcspn(first, "\r\n")] = '\0';
                back = hair_psys_read_text(t, first);
            }
            CHECK(back && (back->flag & HPSYS_SUBSURF) && back->sub_levels == 1 && back->sub_render_levels == 2 &&
                      back->sub_limit == p->sub_limit && back->sub_boundary == p->sub_boundary,
                  "fur-unedited %s: a linha hpsyss do .tlend volta igual", ver);
            hair_psys_free(back);
            fclose(t);
            remove("tlender_test_fur_hpsys.txt");
        }
    }
    blend_import_free(&imp);
    scene_clear(&s);
}

static void test_fur_unedited(void) {
    const char* versions[] = { "v400", "v405", "v501", "v503" };
    for (int vi = 0; vi < 4; vi++) test_fur_unedited_file(versions[vi]);
}

static void test_psys_hair_all(void) {
    const char* versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    for (int vi = 0; vi < 6; vi++) {
        char bpath[600], tpath[600];
        snprintf(bpath, sizeof bpath, "%s/tests/data/psys_hair/psys_%s.blend", TLENDER_SOURCE_DIR, versions[vi]);
        snprintf(tpath, sizeof tpath, "%s/tests/data/psys_hair/psys_%s.txt", TLENDER_SOURCE_DIR, versions[vi]);
        FILE* f = fopen(bpath, "rb");
        if (!f) continue;
        fclose(f);
        int n = 0;
        const float limit = 1e-4f; // measured: 8.3e-5 m at most (one strand of the virtual parents in 4.0), the rest <= 1.5e-5
        float w = psys_cmp_file(bpath, tpath, false, &n, limit);
        CHECK(n == 64 && w < limit, "psys-hair %s: %d sistemas (32 casos x viewport/render) fio a fio como o Blender (pior %.3g m)",
              versions[vi], n, w);
    }
    test_fur_unedited();
    test_psys_hair_scene();
    test_psys_hair_export();
    test_psys_hair_export_native();
}

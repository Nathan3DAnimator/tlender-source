// Material import tests (included by test_core.c, after test_blend_import.c whose JSON reader it shares): the files of
// tools/gen_blend_material_tests.py (tests/data/blend_materials/vNNN/materials.blend + .json), one per Blender version.
// Each material is checked against what the Blender that wrote it holds: the nodes the importer makes (groups expanded,
// reroutes, group sockets and muted nodes left out), the images (relative, packed, found by name), and, where the JSON
// has Cycles' render, the CPU render of the imported scene block by block (and the GPU render against the CPU one).

#define BM_TOL 0.02f       // per channel, mean of a block (Cycles 64 spp, box filter, against Tlender at BM_SPP)
#define BM_TOL_LIT 0.1f    // the Principled BSDF lit by a sun, relative (sharp highlights reach 3: sampling noise of both)
#define BM_SPP 64

static const JV* bm_material(const JV* j, const char* name) {
    const JV* mats = jget(j, "materials");
    for (int i = 0; i < jlen(mats); i++)
        if (strcmp(jstr(jget(jat(mats, i), "name")), name) == 0) return jat(mats, i);
    return NULL;
}

// Mean linear RGB of block (bx, by) of a plane's rectangle in an image (rows from the top).
static void bm_block(const float* img, int w, const JV* rect, int blocks, int bx, int by, float out[3]) {
    int x0 = (int)jnum(jat(rect, 0), 0), y0 = (int)jnum(jat(rect, 1), 0), x1 = (int)jnum(jat(rect, 2), 0),
        y1 = (int)jnum(jat(rect, 3), 0);
    region_mean(img, w, x0 + (x1 - x0) * bx / blocks, y0 + (y1 - y0) * by / blocks, x0 + (x1 - x0) * (bx + 1) / blocks,
                y0 + (y1 - y0) * (by + 1) / blocks, out);
}

static void bm_check_render(const char* tag, Scene* s, const JV* j) {
    const JV* r = jget(j, "render");
    int w = (int)jnum(jget(r, "width"), 0), h = (int)jnum(jget(r, "height"), 0), blocks = (int)jnum(jget(r, "blocks"), 8);
    CHECK(s->render.res_x == w && s->render.res_y == h, "%s: resolução %dx%d", tag, s->render.res_x, s->render.res_y);
    int cam = render_find_camera(s);
    CHECK(cam >= 0, "%s: câmera", tag);
    if (cam < 0) return;
    RenderCamera rc;
    render_camera_from_scene(s, cam, w, h, &rc);
    float* cpu = cpu_image(s, &rc, BM_SPP);
    float* gpu = gpu_image(s, &rc, BM_SPP, NULL);
    if (!cpu) {
        free(gpu);
        return;
    }
    const JV* mats = jget(j, "materials");
    for (int m = 0; m < jlen(mats); m++) {
        const JV* jm = jat(mats, m);
        const char* name = jstr(jget(jm, "name"));
        const JV* jr = jget(jm, "render");
        const JV* rect = jget(jr, "rect");
        const JV* ref = jget(jr, "blocks");
        if (!rect || jlen(ref) != blocks * blocks) continue;
        bool found_by_name = strcmp(name, "ImageFoundByName") == 0; // Blender: missing (magenta); Tlender: found
        float tol = strcmp(name, "PrincipledPBR") == 0 ? BM_TOL_LIT : BM_TOL;
        // Cycles before 4.5 (4.3 and 4.4 not checked) samples the displacement's bump farther away than 4.5+, which
        // Tlender follows: the high-frequency waves of this plane come out up to 0.045 apart
        if (strcmp(name, "DisplacementBump") == 0 && (int)jnum(jget(j, "version"), 0) < 405) tol = 0.05f;
        float worst = 0.0f, worst_gpu = 0.0f, mean_found[3] = { 0, 0, 0 };
        int wb = -1;
        for (int b = 0; b < blocks * blocks; b++) {
            float got[3], g2[3];
            bm_block(cpu, w, rect, blocks, b % blocks, b / blocks, got);
            for (int c = 0; c < 3; c++) {
                // Cycles lets an emission go negative, Tlender clamps it at 0; the lit plane: relative to the value
                float want = (float)jnum(jat(jat(ref, b), c), 0);
                if (want < 0.0f) want = 0.0f;
                float d = fabsf(got[c] - want) / (tol == BM_TOL_LIT ? fmaxf(1.0f, want) : 1.0f);
                if (d > worst) worst = d, wb = b;
                mean_found[c] += got[c] / (float)(blocks * blocks);
            }
            if (gpu) {
                bm_block(gpu, w, rect, blocks, b % blocks, b / blocks, g2);
                for (int c = 0; c < 3; c++) worst_gpu = fmaxf(worst_gpu, fabsf(got[c] - g2[c]));
            }
            const char* only = getenv("TLENDER_BLEND_MAT"); // the blocks of one material, Tlender / Cycles
            if (only && strcmp(only, name) == 0)
                printf("    bloco %2d: %.3f %.3f %.3f / %.3f %.3f %.3f\n", b, got[0], got[1], got[2],
                       jnum(jat(jat(ref, b), 0), 0), jnum(jat(jat(ref, b), 1), 0), jnum(jat(jat(ref, b), 2), 0));
        }
        if (found_by_name) {
            CHECK(!(mean_found[0] > 0.9f && mean_found[2] > 0.9f) && mean_found[0] > 0.5f,
                  "%s %s: imagem achada pelo nome (média %.2f %.2f %.2f)", tag, name, mean_found[0], mean_found[1],
                  mean_found[2]);
        } else {
            CHECK(worst < tol, "%s %s: render igual ao do Cycles (pior bloco %d: diferença %.4f)", tag, name, wb, worst);
        }
        if (gpu) CHECK(worst_gpu < 0.015f * (tol == BM_TOL_LIT ? 3.0f : 1.0f), "%s %s: GPU igual à CPU (diferença %.4f)", tag,
                       name, worst_gpu);
    }
    if (getenv("TLENDER_BLEND_VERBOSE")) { // the render, to look at it
        uint8_t* rgba = malloc((size_t)w * h * 4);
        char path[600];
        if (rgba) {
            render_tonemap_image(cpu, w, h, 0.0f, VIEW_STANDARD, rgba);
            snprintf(path, sizeof path, "blend_materials_%s.png", tag);
            png_write_rgba(path, rgba, w, h);
            free(rgba);
        }
    }
    free(cpu);
    free(gpu);
}

// A converted tree: nodes with their unlinked values, then the links (TLENDER_BLEND_MAT diagnostics).
static void bm_print_tree(const NodeTree* t) {
    for (int n = 0; n < t->node_count; n++) {
        const NodeDef* d = node_def(t->nodes[n].type);
        printf("  %d %s props %d %d %d %d:", n, d->idname, t->nodes[n].prop[0], t->nodes[n].prop[1],
               t->nodes[n].prop[2], t->nodes[n].prop[3]);
        for (int k = 0; k < d->nin; k++)
            if (nodetree_input_link(t, n, k) < 0 && d->in[k].type != SOCK_SHADER)
                printf(" %s=%.3g,%.3g,%.3g", d->in[k].name, t->nodes[n].in[k][0], t->nodes[n].in[k][1], t->nodes[n].in[k][2]);
        printf("\n");
    }
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* L = &t->links[l];
        printf("  %d.%s -> %d.%s\n", L->from, node_def(t->nodes[L->from].type)->out[L->from_sock].name, L->to,
               node_def(t->nodes[L->to].type)->in[L->to_sock].name);
    }
}

static void bm_test_file(const char* dir, const char* tag) {
    char path[600], jpath[600], texdir[700];
    snprintf(path, sizeof path, "%s/materials.blend", dir);
    snprintf(jpath, sizeof jpath, "%s/materials.json", dir);
    JV* j = j_load(jpath);
    CHECK(j != NULL, "%s: referência %s", tag, jpath);
    if (!j) return;
    // Packed images go to a temporary folder (not next to the test file)
    char tmp[512];
    snprintf(tmp, sizeof tmp, "%s", getenv("TEMP") ? getenv("TEMP") : ".");
    snprintf(texdir, sizeof texdir, "%s/tlender_test_blend_materials_%s", tmp, tag);
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false; // the render settings and the world come with the scene
    opt.textures_dir = texdir;
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    CHECK(ok, "%s: importar: %s", tag, err);
    if (!ok) {
        j_free(j);
        return;
    }
    char rep[2048];
    blend_import_report(&imp, rep, sizeof rep);
    // Images: one relative, one packed (extracted), one found by name; nothing missing
    CHECK(imp.extracted_images == 1 && imp.found_images == 1 && imp.missing_images == 0 && imp.packed_images == 0,
          "%s: imagens (relatório '%s')", tag, rep);
    CHECK(imp.ignored_nodes == 0 && imp.ignored_links == 0 && imp.truncated_trees == 0 && imp.node_groups == 0,
          "%s: nada ignorado (relatório '%s')", tag, rep);
    CHECK(imp.expanded_groups == 2 && imp.muted_nodes == 1, "%s: %d grupos expandidos, %d node mudo", tag,
          imp.expanded_groups, imp.muted_nodes);
    // Each material: the nodes Blender's tree flattens to, image paths that exist
    const JV* mats = jget(j, "materials");
    for (int m = 0; m < jlen(mats); m++) {
        const JV* jm = jat(mats, m);
        const char* name = jstr(jget(jm, "name"));
        int mi = bi_find_material(&s, name);
        CHECK(mi >= 0, "%s: material %s", tag, name);
        if (mi < 0) continue;
        const NodeTree* t = s.materials[mi].tree;
        const char* only = getenv("TLENDER_BLEND_MAT"); // the converted tree of one material
        if (only && strcmp(only, name) == 0) {
            bm_print_tree(t);
        }
        int want = (int)jnum(jget(jm, "flat_nodes"), 0);
        // "Groups": one node more: 4.x converts a color reaching a float group output (a Math node); 5.x gives the
        // texture's Vector the group input's value (a Combine XYZ)
        if (strcmp(name, "Groups") == 0) want++;
        CHECK(t->node_count == want, "%s %s: %d nodes (esperados %d)", tag, name, t->node_count, want);
        for (int n = 0; n < t->node_count; n++) {
            if (t->nodes[n].type != NODE_TEX_IMAGE) continue;
            FILE* f = tl_fopen(t->nodes[n].image, "rb");
            CHECK(f != NULL, "%s %s: imagem '%s' existe", tag, name, t->nodes[n].image);
            if (f) fclose(f);
        }
        SvmCompiled c;
        svm_compile_material(t, &c, true);
        CHECK(c.ok, "%s %s: compila (%s)", tag, name, c.error);
        svm_compiled_free(&c);
    }
    // The packed image went to the folder asked for; the relative ones resolve to tests/data/blend_materials/textures
    int packed = -1, rel = -1;
    for (int mi = 0; mi < s.material_count; mi++) {
        const NodeTree* t = s.materials[mi].tree;
        for (int n = 0; n < t->node_count; n++) {
            if (t->nodes[n].type != NODE_TEX_IMAGE) continue;
            if (strcmp(s.materials[mi].name, "ImagePacked") == 0) packed = mi * 1000 + n;
            if (strcmp(s.materials[mi].name, "ImageRelative") == 0) rel = mi * 1000 + n;
        }
    }
    if (packed >= 0) {
        const char* p = s.materials[packed / 1000].tree->nodes[packed % 1000].image;
        CHECK(strstr(p, "tlender_test_blend_materials_") && strstr(p, "packed.png"), "%s: imagem empacotada em '%s'",
              tag, p);
    }
    if (rel >= 0) {
        char want[700];
        snprintf(want, sizeof want, "%s/tests/data/blend_materials/textures/color.png", TLENDER_SOURCE_DIR);
        CHECK(bi_same_path(s.materials[rel / 1000].tree->nodes[rel % 1000].image, want), "%s: caminho relativo '%s'", tag,
              s.materials[rel / 1000].tree->nodes[rel % 1000].image);
    }
    // Importing again reuses the extracted file
    BlendImport imp2;
    Scene s2;
    scene_init_empty(&s2);
    if (blend_import_file(&s2, path, &opt, &imp2, err, sizeof err)) {
        int again = bi_find_material(&s2, "ImagePacked");
        const NodeTree* t2 = again >= 0 ? s2.materials[again].tree : NULL;
        bool same = false;
        for (int n = 0; t2 && packed >= 0 && n < t2->node_count; n++)
            if (t2->nodes[n].type == NODE_TEX_IMAGE)
                same = strcmp(t2->nodes[n].image, s.materials[packed / 1000].tree->nodes[packed % 1000].image) == 0;
        CHECK(same && imp2.extracted_images == 1, "%s: a segunda importação reaproveita o arquivo extraído", tag);
        blend_import_free(&imp2);
    }
    scene_clear(&s2);
    if (jget(j, "render")) bm_check_render(tag, &s, j);
    blend_import_free(&imp);
    scene_clear(&s);
    j_free(j);
}

// The VM's stack: values packed by lifetime. A chain of 200 Vector Math nodes (600 values, more than the 255 slots)
// compiles into a few slots and renders the sum (CPU and GPU).
static void bm_test_stack(void) {
    printf("pilha da VM: valores reaproveitados pelo tempo de vida\n");
    static Scene s;
    scene_init_empty(&s);
    int pl = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    int m = scene_add_material(&s, "Cadeia");
    NodeTree* t = s.materials[m].tree;
    nodetree_init(t);
    int outn = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 0, 0);
    int em = nodetree_add_node(t, NODE_EMISSION, -200, 0);
    nodetree_link(t, em, 0, outn, 0);
    int prev = -1;
    for (int i = 0; i < 200; i++) {
        int v = nodetree_add_node(t, NODE_VECTOR_MATH, -400.0f - (float)i, 0);
        t->nodes[v].prop[0] = VMATH_ADD;
        float* b = t->nodes[v].in[1];
        b[0] = 0.001f, b[1] = 0.002f, b[2] = 0.003f;
        if (prev >= 0) nodetree_link(t, prev, 0, v, 0);
        prev = v;
    }
    nodetree_link(t, prev, 0, em, 0);
    SvmCompiled c;
    svm_compile_material(t, &c, true);
    CHECK(c.ok && c.stack_used > 0 && c.stack_used <= 12, "200 nodes cabem em %d slots (%s)", c.stack_used, c.error);
    svm_compiled_free(&c);
    object_set_material(&s.objects[pl], m);
    RenderCamera rc = cam_down(v3(0, 0, 5), 0.5f, 16, 16);
    float* cpu = cpu_image(&s, &rc, 4);
    float* gpu = gpu_image(&s, &rc, 4, NULL);
    float a[3], b[3];
    if (cpu) {
        region_mean(cpu, 16, 0, 0, 16, 16, a);
        CHECK(fabsf(a[0] - 0.2f) < 1e-3f && fabsf(a[1] - 0.4f) < 1e-3f && fabsf(a[2] - 0.6f) < 1e-3f,
              "soma da cadeia na CPU (%.4f %.4f %.4f)", a[0], a[1], a[2]);
    }
    if (cpu && gpu) {
        region_mean(gpu, 16, 0, 0, 16, 16, b);
        CHECK(fabsf(a[0] - b[0]) < 1e-4f && fabsf(a[2] - b[2]) < 1e-4f, "GPU igual à CPU");
    }
    free(cpu);
    free(gpu);
    scene_clear(&s);
}

static void test_blend_materials_all(void) {
    printf("Materiais do .blend\n");
    bm_test_stack();
    static const char* versions[] = { "v400", "v402", "v405", "v500", "v501", "v503" };
    int found = 0, rendered = 0;
    for (size_t i = 0; i < sizeof versions / sizeof versions[0]; i++) {
        char dir[512], probe[600];
        snprintf(dir, sizeof dir, "%s/tests/data/blend_materials/%s", TLENDER_SOURCE_DIR, versions[i]);
        snprintf(probe, sizeof probe, "%s/materials.blend", dir);
        FILE* f = tl_fopen(probe, "rb");
        if (!f) continue;
        fclose(f);
        found++;
        snprintf(probe, sizeof probe, "%s/materials.json", dir);
        JV* j = j_load(probe);
        rendered += j && jget(j, "render") ? 1 : 0;
        j_free(j);
        bm_test_file(dir, versions[i]);
    }
    CHECK(found == (int)(sizeof versions / sizeof versions[0]) && rendered >= 1,
          "arquivos de teste de materiais de %d versões do Blender (%d com o render do Cycles)", found, rendered);
}

// tlender_tests blend-survey <list.txt>: imports every .blend of a list (one path per line; packed images go to a
// temporary folder) and prints, per file, what the material import reports and whether every material compiles; then
// the node types without an equivalent over all the files. To find what real files need (the user's models).
static int test_blend_survey(const char* list) {
    FILE* lf = tl_fopen(list, "rb");
    if (!lf) {
        printf("lista %s não abre\n", list);
        return 1;
    }
    char texdir[600];
    snprintf(texdir, sizeof texdir, "%s/tlender_survey_textures", getenv("TEMP") ? getenv("TEMP") : ".");
    char line[2048];
    struct { char name[64]; int files; } types[256];
    int ntypes = 0, files = 0, refused = 0, failed = 0;
    long long tot_mats = 0, bad_compile = 0, missing = 0, packed_bad = 0, extracted = 0, found = 0, truncated = 0,
              groups_bad = 0, groups = 0, approx = 0, ignored = 0;
    while (fgets(line, sizeof line, lf)) {
        size_t n = strlen(line);
        while (n && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = '\0';
        if (!n) continue;
        files++;
        BlendFileInfo info;
        char err[256] = "";
        if (!blend_probe(line, &info, err, sizeof err)) {
            printf("[erro] %s: %s\n", line, err);
            failed++;
            continue;
        }
        if (info.version < 280) {
            printf("[%d.%d recusado] %s\n", info.version / 100, info.version % 100, line);
            refused++;
            continue;
        }
        Scene s;
        scene_init_empty(&s);
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = false;
        opt.animation = false;
        opt.textures_dir = texdir;
        double t0 = tl_time_seconds();
        if (!blend_import_file(&s, line, &opt, &imp, err, sizeof err)) {
            printf("[erro] %s: %s\n", line, err);
            failed++;
            scene_clear(&s);
            continue;
        }
        int bad = 0, nodes_max = 0;
        char first_bad[160] = "";
        for (int m = 0; m < s.material_count; m++) {
            SvmCompiled c;
            svm_compile_material(s.materials[m].tree, &c, true);
            if (!c.ok) {
                if (!bad) snprintf(first_bad, sizeof first_bad, " (%s: %s)", s.materials[m].name, c.error);
                bad++;
            }
            if (s.materials[m].tree->node_count > nodes_max) nodes_max = s.materials[m].tree->node_count;
            svm_compiled_free(&c);
        }
        printf("[%d.%d] %s: %d materiais (até %d nodes), %d grupos, %.1f s; %d não compilam%s; imagens: %d faltando, %d "
               "extraídas, %d achadas, %d empacotadas sem gravar; nodes: %d sem equivalente %s, %d aproximados, %d "
               "cortados, %d grupos sem árvore\n",
               info.version / 100, info.version % 100, line, s.material_count, nodes_max, imp.expanded_groups,
               tl_time_seconds() - t0, bad, first_bad, imp.missing_images, imp.extracted_images, imp.found_images,
               imp.packed_images, imp.ignored_nodes, imp.ignored_types, imp.approx_nodes, imp.truncated_trees,
               imp.node_groups);
        tot_mats += s.material_count;
        bad_compile += bad;
        missing += imp.missing_images;
        packed_bad += imp.packed_images;
        extracted += imp.extracted_images;
        found += imp.found_images;
        truncated += imp.truncated_trees;
        groups_bad += imp.node_groups;
        groups += imp.expanded_groups;
        approx += imp.approx_nodes;
        ignored += imp.ignored_nodes;
        // The ignored kinds ("Curve, Bevel, ShaderNodeX"): only the shader node ones
        for (char* tok = strtok(imp.ignored_types, ", "); tok; tok = strtok(NULL, ", ")) {
            if (strncmp(tok, "ShaderNode", 10) != 0 && strncmp(tok, "Node", 4) != 0) continue;
            int k = 0;
            while (k < ntypes && strcmp(types[k].name, tok) != 0) k++;
            if (k == ntypes && ntypes < 256) {
                snprintf(types[ntypes].name, sizeof types[ntypes].name, "%s", tok);
                types[ntypes++].files = 0;
            }
            if (k < 256) types[k].files++;
        }
        blend_import_free(&imp);
        scene_clear(&s);
    }
    fclose(lf);
    printf("\n%d arquivos: %d recusados (antes do 2.80), %d com erro\n", files, refused, failed);
    printf("%lld materiais, %lld não compilam, %lld grupos expandidos, %lld sem árvore, %lld cortados\n", tot_mats,
           bad_compile, groups, groups_bad, truncated);
    printf("imagens: %lld faltando, %lld extraídas, %lld achadas pelo nome, %lld empacotadas sem gravar\n", missing,
           extracted, found, packed_bad);
    printf("nodes: %lld sem equivalente, %lld aproximados\n", ignored, approx);
    for (int k = 0; k < ntypes; k++) printf("  %s: %d arquivos\n", types[k].name, types[k].files);
    return 0;
}

// tlender_tests ltree-probe <file.blend|file.tlend>: the light tree of a real scene checked at 4000 random points of its
// bounds (random normal, or none): the sum of every light's pick pdf (1) and, at 40 of them, how often 100k stratified
// picks choose each light against its pdf.
static int test_ltree_probe(const char* path) {
    static Scene s;
    char err[256] = "";
    scene_init_empty(&s);
    bool ok;
    if (strstr(path, ".blend")) {
        BlendImport imp;
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = false;
        ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    } else {
        View3D v;
        view3d_init(&v);
        ok = scene_load_file(&s, &v, path, err, sizeof err);
    }
    RenderScene rs;
    if (!ok || !render_scene_build(&s, &rs, err, sizeof err)) {
        printf("cena: %s\n", err);
        return 1;
    }
    vec3 lo = v3(1e30f, 1e30f, 1e30f), hi = v3(-1e30f, -1e30f, -1e30f);
    for (uint32_t i = 0; i < rs.ntris * 3; i++) {
        vec3 p = v3(rs.verts[i * 3], rs.verts[i * 3 + 1], rs.verts[i * 3 + 2]);
        lo = v3(fminf(lo.x, p.x), fminf(lo.y, p.y), fminf(lo.z, p.z));
        hi = v3(fmaxf(hi.x, p.x), fmaxf(hi.y, p.y), fmaxf(hi.z, p.z));
    }
    uint32_t rng = 12345u;
    double worst_sum = 0.0, worst_freq = 0.0, worst_pick = 0.0;
    int probes = 0;
    for (int k = 0; k < 4000; k++) {
        float r[6];
        for (int j = 0; j < 6; j++) {
            rng = rng * 1664525u + 1013904223u;
            r[j] = (float)(rng >> 8) / 16777216.0f;
        }
        vec3 P = v3(lo.x + (hi.x - lo.x) * r[0], lo.y + (hi.y - lo.y) * r[1], lo.z + (hi.z - lo.z) * r[2]);
        vec3 N = k % 3 == 0 ? v3(0, 0, 0) : v3_norm(v3(r[3] - 0.5f, r[4] - 0.5f, r[5] - 0.5f));
        double sum, fe, pe;
        if (!render_light_tree_probe(&rs, P, N, 20000, &sum, &fe, &pe)) {
            printf("sem árvore de luzes nesta cena\n");
            render_scene_free(&rs);
            return 1;
        }
        bool zero = sum == 0.0; // every light behind the normal
        if (!zero && fabs(sum - 1.0) > worst_sum) {
            worst_sum = fabs(sum - 1.0);
            if (worst_sum > 1e-3)
                printf("  ponto (%.3f %.3f %.3f) normal (%.2f %.2f %.2f): soma %.5f\n", P.x, P.y, P.z, N.x, N.y, N.z, sum);
        }
        if (fe > 3e-3) printf("  ponto (%.3f %.3f %.3f) normal (%.2f %.2f %.2f): frequência x pdf %.4f, soma %.4f\n", P.x, P.y, P.z, N.x, N.y, N.z, fe, sum);
        {
            if (fe > worst_freq) worst_freq = fe;
            if (pe > worst_pick) worst_pick = pe;
            probes++;
        }
    }
    printf("ltree-probe: pior |soma - 1| %.2e, pior frequência x pdf %.2e, pior pdf da escolha x pdf %.2e (%d pontos com "
           "frequência)\n", worst_sum, worst_freq, worst_pick, probes);
    render_scene_free(&rs);
    return worst_sum < 1e-3 && worst_freq < 5e-3 && worst_pick < 1e-3 ? 0 : 1;
}

// tlender_tests blend-render <file.blend> <out.png> [samples] [width]: imports a .blend (replacing the scene; packed
// images to a temporary folder) and renders its camera on the GPU (CPU without one), tonemapped with the file's view
// transform and exposure. To put Tlender's picture of a real file next to Blender's.
static int test_blend_render(int argc, char** argv) {
    const char* path = argv[2];
    const char* out = argv[3];
    int spp = argc > 4 ? atoi(argv[4]) : 64, width = argc > 5 ? atoi(argv[5]) : 640;
    char texdir[600], err[256] = "";
    snprintf(texdir, sizeof texdir, "%s/tlender_render_textures", getenv("TEMP") ? getenv("TEMP") : ".");
    static Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    opt.textures_dir = texdir;
    if (!blend_import_file(&s, path, &opt, &imp, err, sizeof err)) {
        printf("importar: %s\n", err);
        return 1;
    }
    char rep[2048];
    blend_import_report(&imp, rep, sizeof rep);
    printf("%s\n", rep);
    const char* only = getenv("TLENDER_BLEND_MAT"); // one material: the file's node names, then the converted tree
    for (int m = 0; only && m < imp.material_count; m++) {
        if (strcmp(imp.materials[m].name, only) != 0 || imp.materials[m].tl_material < 0) continue;
        const BlendNodeTree* bt = &imp.materials[m].tree;
        for (int n = 0; n < bt->node_count; n++)
            if (bt->nodes[n].tl_node >= 0) printf("  %d = %s\n", bt->nodes[n].tl_node, bt->nodes[n].name);
        bm_print_tree(s.materials[imp.materials[m].tl_material].tree);
    }
    blend_import_free(&imp);
    int cam = render_find_camera(&s);
    if (cam < 0) {
        printf("sem câmera\n");
        return 1;
    }
    int w = width, h = s.render.res_x > 0 ? (int)((float)width * (float)s.render.res_y / (float)s.render.res_x + 0.5f) : width;
    RenderCamera rc;
    render_camera_from_scene(&s, cam, w, h, &rc);
    g_gpu_ok = test_gpu_device(err, sizeof err);
    float* img = g_gpu_ok ? gpu_image(&s, &rc, spp, NULL) : cpu_image(&s, &rc, spp);
    if (!img) return 1;
    uint8_t* rgba = malloc((size_t)w * h * 4);
    render_tonemap_image(img, w, h, s.render.exposure, s.render.view_transform, rgba);
    bool ok = png_write_rgba(out, rgba, w, h);
    printf("%s %dx%d, %d amostras: %s\n", g_gpu_ok ? "GPU" : "CPU", w, h, spp, ok ? out : "falhou");
    free(rgba);
    free(img);
    if (g_gpu_ok) gpu_device_destroy(&g_gpu);
    scene_clear(&s);
    return ok ? 0 : 1;
}

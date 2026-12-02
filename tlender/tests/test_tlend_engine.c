// The .tlend for the Rivora Engine (tlend_engine.h, the Engine's Q19): which objects get an evaluated mesh, the file's
// "evalmeshes" block and "bake" lines in the syntax the Engine's importer reads (RealEngine/src/tlend_import.c,
// import_mods.inc), the baked images (a procedural surface's PBR maps, an AO node's Color / AO), the round trip (the
// Tlender opens the exported file as the scene it was) and a normal save without any of it. Mode "tlend-engine".
#include "../src/material_presets.h"
#include "../src/modifier_eval.h"
#include "../src/tlend_engine.h"

static char g_te_dir[600];

static const char* te_path(const char* name) {
    static char buf[4][800];
    static int k = 0;
    k = (k + 1) & 3;
    if (!g_te_dir[0]) {
        snprintf(g_te_dir, sizeof g_te_dir, "tlender_tlend_engine_tmp");
        _mkdir(g_te_dir);
    }
    snprintf(buf[k], sizeof buf[k], "%s/%s", g_te_dir, name);
    return buf[k];
}

static char* te_read_text(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* t = n >= 0 ? malloc((size_t)n + 1) : NULL;
    if (t && fread(t, 1, (size_t)n, f) != (size_t)n) free(t), t = NULL;
    if (t) t[n] = 0;
    fclose(f);
    return t;
}

// The next line of text (NULL at the end); the line is cut at its '\n'
static char* te_next_line(char** at) {
    if (!*at || !**at) return NULL;
    char* l = *at;
    char* e = strchr(l, '\n');
    if (e) *e = 0, *at = e + 1;
    else *at = l + strlen(l);
    size_t n = strlen(l);
    if (n && l[n - 1] == '\r') l[n - 1] = 0;
    return l;
}

// Mean of a baked PNG's RGB (0..1), false when it can't be read or is not res x res
static bool te_png_mean(const char* path, int res, float mean[3]) {
    int w = 0, h = 0;
    char err[128];
    uint8_t* px = png_read_rgba(path, &w, &h, err, sizeof err);
    if (!px) return false;
    double acc[3] = { 0, 0, 0 };
    for (int i = 0; i < w * h; i++)
        for (int k = 0; k < 3; k++) acc[k] += px[i * 4 + k] / 255.0;
    free(px);
    for (int k = 0; k < 3; k++) mean[k] = (float)(acc[k] / (w * h > 0 ? w * h : 1));
    return w == res && h == res;
}

static int te_material_with(const Scene* s, int node_type) {
    for (int i = 0; i < s->material_count; i++)
        for (int n = 0; s->materials[i].tree && n < s->materials[i].tree->node_count; n++)
            if (s->materials[i].tree->nodes[n].type == node_type) return i;
    return -1;
}

static void test_tlend_engine_all(void) {
    CHECK(io_format(IO_FMT_TLEND_ENGINE) == &g_io_tlend_engine && g_io_tlend_engine.can_export && !g_io_tlend_engine.can_import,
          "tlend-engine: formato registrado");
    static Scene s;
    scene_init_empty(&s);
    // 0: a cube with a Bevel (the Engine loses it), 1: a plain cube, 2: a Subdivision over creased edges, 3: a Subdivision
    int bev = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int plain = scene_add_primitive(&s, PRIM_CUBE, v3(3, 0, 0));
    int crease = scene_add_primitive(&s, PRIM_CUBE, v3(6, 0, 0));
    int sub = scene_add_primitive(&s, PRIM_CUBE, v3(9, 0, 0));
    int mb = mods_add(&s, bev, MOD_BEVEL);
    mods_add(&s, crease, MOD_SUBSURF);
    mods_add(&s, sub, MOD_SUBSURF);
    Mesh* cm = &s.meshes[s.objects[crease].mesh];
    if (cm->edge_count) mesh_set_edge_crease(cm, 0, 1.0f);
    CHECK(mb >= 0, "tlend-engine: Bevel adicionado");
    CHECK(tlend_engine_wants_evalmesh(&s, bev), "tlend-engine: o Bevel pede a malha avaliada");
    CHECK(!tlend_engine_wants_evalmesh(&s, plain), "tlend-engine: sem modificador, nenhuma");
    CHECK(tlend_engine_wants_evalmesh(&s, crease), "tlend-engine: Subdivisão com vincos pede a malha avaliada");
    CHECK(!tlend_engine_wants_evalmesh(&s, sub), "tlend-engine: Subdivisão sem vincos a Engine faz sozinha");

    // materials: the Soil preset on the Bevel cube, an AO node into a Principled's Base Color on the plain one
    int soil = scene_add_material_preset(&s, MATPRESET_SOIL);
    object_set_material(&s.objects[bev], soil);
    int aom = scene_add_material(&s, "AO");
    object_set_material(&s.objects[plain], aom);
    NodeTree* at = aom >= 0 ? s.materials[aom].tree : NULL;
    int ao = -1, pr = -1;
    for (int n = 0; at && n < at->node_count; n++)
        if (at->nodes[n].type == NODE_BSDF_PRINCIPLED) pr = n;
    if (at) {
        ao = nodetree_add_node(at, NODE_AMBIENT_OCCLUSION, -300, 0);
        if (ao >= 0) {
            at->nodes[ao].in[0][0] = 0.8f, at->nodes[ao].in[0][1] = 0.2f, at->nodes[ao].in[0][2] = 0.1f;
            nodetree_link(at, ao, 0, pr, 0);
        }
    }
    CHECK(soil >= 0 && ao >= 0 && pr >= 0, "tlend-engine: materiais montados");
    int soil_node = -1;
    const NodeTree* st = soil >= 0 ? s.materials[soil].tree : NULL;
    for (int n = 0; st && n < st->node_count; n++)
        if (st->nodes[n].type == NODE_SIM_SOIL) soil_node = n;
    CHECK(soil_node >= 0 && tlend_engine_bakes_node(st, soil_node), "tlend-engine: a Terra é assada");
    CHECK(at && tlend_engine_bakes_node(at, ao), "tlend-engine: o AO é assado");
    CHECK(at && !tlend_engine_bakes_node(at, pr), "tlend-engine: o Principled não");

    scene_update_world(&s);
    mods_evaluate(&s, -1);
    const char* path = te_path("cena.tlend");
    TlendEngineOptions o;
    tlend_engine_options_default(&o);
    o.resolution = 256;
    IoReport rep;
    memset(&rep, 0, sizeof rep);
    char err[256] = "";
    double t0 = tl_time_seconds();
    bool ok = tlend_engine_export(&s, path, &o, &rep, err, sizeof err);
    double ms = (tl_time_seconds() - t0) * 1000.0;
    printf("  tlend-engine: exportado em %.0f ms, %d imagens%s%s\n", ms, rep.images, rep.warnings[0] ? "\n" : "", rep.warnings);
    CHECK(ok, "tlend-engine: exportou (%s)", err);
    CHECK(rep.images == 4, "tlend-engine: 4 imagens (3 da Terra, a Cor do AO): %d", rep.images);

    // the file, line by line as the Engine reads it
    char* text = te_read_text(path);
    CHECK(text != NULL, "tlend-engine: arquivo lido");
    int evals = -1, evalmesh_lines = 0, bad_mesh = 0, bakes = 0, bad_bake = 0, ends = 0;
    bool eval_before_end = false, saw_bevel_obj = false;
    char soil_files[4][300] = { "", "", "", "" };
    int soil_n = 0, ao_n = 0;
    char cur_mat[128] = "";
    char* cur = text;
    char* l;
    while ((l = te_next_line(&cur)) != NULL) {
        if (strncmp(l, "material ", 9) == 0) snprintf(cur_mat, sizeof cur_mat, "%s", l + 9);
        if (strcmp(l, "end") == 0) {
            ends++;
            if (evals > 0 && ends == 1) eval_before_end = true;
        }
        if (sscanf(l, "evalmeshes %d", &evals) == 1) continue;
        int oi = -1;
        unsigned nv = 0, nf = 0;
        if (strncmp(l, "evalmesh ", 9) == 0 && sscanf(l + 9, "%d %u %u", &oi, &nv, &nf) == 3) { // v lines, then f + t
            evalmesh_lines++;
            saw_bevel_obj |= oi == bev;
            for (unsigned k = 0; k < nv; k++) {
                char* v = te_next_line(&cur);
                if (!v || v[0] != 'v' || v[1] != ' ') bad_mesh++;
            }
            for (unsigned k = 0; k < nf; k++) {
                char* f = te_next_line(&cur);
                char* t = te_next_line(&cur);
                if (!f || f[0] != 'f' || !t || t[0] != 't') bad_mesh++;
            }
            char* vg = te_next_line(&cur);
            if (!vg || strncmp(vg, "vgroups ", 8) != 0) bad_mesh++;
            CHECK(oi == bev ? nv > 8 && nf > 6 : true, "tlend-engine: o Bevel tem mais que o cubo (%u v, %u f)", nv, nf);
            continue;
        }
        if (strncmp(l, "bake ", 5) == 0) {
            int so = -1, cs = -1, used = 0;
            bakes++;
            if (sscanf(l + 5, "%d %d %n", &so, &cs, &used) < 2 || !used || (cs != 0 && cs != 1)) bad_bake++;
            const char* file = l + 5 + used;
            char full[900];
            snprintf(full, sizeof full, "%s/%s", g_te_dir, file);
            FILE* f = tl_fopen(full, "rb");
            if (!f) bad_bake++;
            else fclose(f);
            if (strstr(cur_mat, "Terra") || strstr(cur_mat, "Soil")) {
                if (soil_n < 4) snprintf(soil_files[soil_n], sizeof soil_files[0], "%s", full);
                soil_n++;
                if (so != 0) bad_bake++;
            } else if (strcmp(cur_mat, "AO") == 0) {
                ao_n++;
            }
        }
    }
    free(text);
    CHECK(evals == 2 && evalmesh_lines == 2 && saw_bevel_obj, "tlend-engine: evalmeshes 2 (Bevel e vincos): %d / %d", evals,
          evalmesh_lines);
    CHECK(bad_mesh == 0, "tlend-engine: blocos evalmesh como um bloco mesh (%d erros)", bad_mesh);
    CHECK(eval_before_end, "tlend-engine: evalmeshes antes do end");
    CHECK(bakes == 4 && bad_bake == 0, "tlend-engine: linhas bake (%d, %d erradas)", bakes, bad_bake);
    CHECK(soil_n == 3 && ao_n == 1, "tlend-engine: Terra com 3 mapas e AO com a Cor (%d, %d)", soil_n, ao_n);
    // the Soil's maps: an earthy base color, its roughness (0.9 in the preset), a normal map pointing out
    float m[3];
    if (soil_n >= 3) {
        bool r0 = te_png_mean(soil_files[0], 256, m);
        CHECK(r0 && strstr(soil_files[0], "_basecolor") && m[0] > 0.08f && m[0] > m[2], "tlend-engine: cor da Terra (%.2f %.2f %.2f)",
              m[0], m[1], m[2]);
        bool r1 = te_png_mean(soil_files[1], 256, m);
        CHECK(r1 && strstr(soil_files[1], "_roughness") && m[0] > 0.5f, "tlend-engine: rugosidade da Terra (%.2f)", m[0]);
        bool r2 = te_png_mean(soil_files[2], 256, m);
        CHECK(r2 && strstr(soil_files[2], "_normal") && m[2] > 0.75f && fabsf(m[0] - 0.5f) < 0.1f && fabsf(m[1] - 0.5f) < 0.1f,
              "tlend-engine: normal da Terra para fora (%.2f %.2f %.2f)", m[0], m[1], m[2]);
    }

    // the Tlender opens it as the scene it was (the bake lines and the evaluated meshes skipped)
    static Scene back;
    scene_init_empty(&back);
    View3D v;
    view3d_init(&v);
    bool loaded = scene_load_file(&back, &v, path, err, sizeof err);
    CHECK(loaded, "tlend-engine: o Tlender abre o arquivo exportado (%s)", err);
    if (loaded) {
        CHECK(back.object_count == s.object_count && back.material_count == s.material_count,
              "tlend-engine: mesmos objetos e materiais (%d/%d, %d/%d)", back.object_count, s.object_count,
              back.material_count, s.material_count);
        const Mesh* a = &s.meshes[s.objects[bev].mesh];
        const Mesh* b = &back.meshes[back.objects[bev].mesh];
        CHECK(a->vert_count == b->vert_count && a->face_count == b->face_count, "tlend-engine: a malha de base volta igual");
        int am = te_material_with(&back, NODE_AMBIENT_OCCLUSION);
        CHECK(am >= 0 && back.materials[am].tree->node_count == at->node_count, "tlend-engine: a árvore do AO volta igual");
    }
    scene_clear(&back);

    // a normal save writes neither
    const char* plain_path = te_path("normal.tlend");
    CHECK(scene_save_file(&s, &v, plain_path, err, sizeof err), "tlend-engine: gravação normal");
    char* nt = te_read_text(plain_path);
    CHECK(nt && !strstr(nt, "\nevalmesh") && !strstr(nt, "\nbake "), "tlend-engine: a gravação normal não leva evalmesh nem bake");
    free(nt);
    scene_clear(&s);
}

static int test_tlend_engine_main(void) {
    test_tlend_engine_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

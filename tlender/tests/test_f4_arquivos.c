// Block F4-6 of the plan (files and video). Included by test_core.c after test_f4_usd.c; each item has its own mode.
//
// M6a (mode "blend-legacy" [files...]): .blend files of Blender 2.7x. Without arguments, the 2.79 files of the
// repository (tests/data/blend/v279, against Blender 4.5 and 2.79 themselves) and the 2.78/2.79 files found on
// this machine (the user's: they are not in the repository; a file that is missing is said and skipped). Each one: the
// probe accepts it with the 2.7x note, the import (replacing an empty scene) gives objects, the layers as collections,
// what was discarded in the report, and appending it twice keeps the first copy.
#include "blend_import.h"
#include "seq_render.h"
#include "sequencer.h"

// .blend files saved by Blender 2.7x on this machine: TLENDER_M6A_FILES, separated by ";" (none: only the warning test)

static void m6a_one(const char* path) {
    BlendFileInfo info;
    char err[512] = "";
    if (!blend_probe(path, &info, err, sizeof err)) {
        printf("  %s: não está nesta máquina (%s): pulado\n", path, err);
        return;
    }
    printf("  %s (%s)\n", path, info.label);
    CHECK(info.version >= 270 && info.version < 280, "  versão 2.7x (%d)", info.version);
    CHECK(info.supported && info.note[0], "  aceito com o aviso do 2.7x (%s)", info.note);
    Scene s;
    scene_init_empty(&s);
    BlendImportOptions opt;
    blend_import_options_default(&opt);
    opt.append = false;
    BlendImport imp;
    double t0 = tl_time_seconds();
    bool ok = blend_import_file(&s, path, &opt, &imp, err, sizeof err);
    double dt = tl_time_seconds() - t0;
    CHECK(ok, "  importado em %.2f s (%s)", dt, err);
    if (ok) {
        char rep[4096];
        blend_import_report(&imp, rep, sizeof rep);
        printf("    %d objetos, %d malhas, %llu triângulos, %d materiais, %d luzes, %d armatures, %d actions, %d coleções\n",
               imp.objects, imp.meshes, (unsigned long long)imp.triangles, imp.materials_created, imp.lights,
               imp.armatures, imp.actions, s.colls.count);
        printf("    relatório: %s\n", rep[0] ? rep : "(nada)");
        CHECK(imp.objects > 0 && s.object_count == imp.objects, "  objetos na cena (%d)", s.object_count);
        CHECK(imp.legacy_layers > 0 && s.colls.count >= imp.legacy_layers + 1,
              "  camadas viraram coleções (%d camadas, %d coleções)", imp.legacy_layers, s.colls.count);
        CHECK(imp.legacy_layers == 0 || strstr(rep, "2.7x") != NULL, "  o relatório diz das camadas do 2.7x");
        bool names_ok = true;
        for (int k = 1; k < s.colls.count; k++)
            if (!s.colls.items[k].exclude && strncmp(s.colls.items[k].name, "Collection ", 11) != 0) names_ok = false;
        CHECK(names_ok, "  coleções \"Collection N\" como no Blender 2.80 (os grupos: excluídas)");
        int meshes_ok = 0, meshes = 0;
        for (int i = 0; i < s.object_count; i++) {
            if (s.objects[i].type != OBJ_MESH) continue;
            meshes++;
            const Mesh* m = &s.meshes[s.objects[i].mesh];
            // a mesh empty in the file stays empty (prime_release has one); one with vertices has faces or edges
            if (m->vert_count == 0 || m->face_count > 0 || m->edge_count > 0) meshes_ok++;
            if (m->vert_count == 0) printf("    malha vazia no arquivo: %s\n", s.objects[i].name);
        }
        CHECK(meshes == 0 || meshes_ok == meshes, "  malhas com vértices têm faces ou arestas (%d de %d)", meshes_ok, meshes);
        if (imp.legacy_bi_materials || imp.legacy_textures)
            CHECK(strstr(rep, "Blender Internal") != NULL, "  o relatório diz o que do Blender Internal foi descartado");
        // appending the same file: the first copy stays, names get .001
        int before = s.object_count;
        BlendImport imp2;
        opt.append = true;
        bool ok2 = blend_import_file(&s, path, &opt, &imp2, err, sizeof err);
        CHECK(ok2 && s.object_count == before + imp2.objects, "  anexado de novo: %d + %d objetos", before, imp2.objects);
        if (ok2) blend_import_free(&imp2);
        blend_import_free(&imp);
    }
    scene_clear(&s);
}

// The Blender 2.79 files of the repository (tests/data/blend/v279, tools/gen_blend_279_tests.py run in Blender 2.79b):
// each against the same file opened in Blender 4.5 (<name>.json, Blender's own versioning: objects, matrices, meshes,
// cameras, lights, materials, render, world) and against what Blender 2.79 saw (<name>.279.json: layers, groups, the
// Blender Internal settings, the evaluation at a few frames).
// verts: also the deformed vertices (against Blender 4.5: the B-Bones of 2.79 deform differently, see the note)
static void m6a_eval(const char* tag, Scene* s, const JV* j, bool verts_too) {
    const JV* objs = jget(j, "objects");
    const JV* frames = jget(j, "sample_frames");
    float worst_obj = 0.0f, worst_bone = 0.0f, worst_vert = 0.0f;
    int bones = 0, verts = 0;
    char wo[96] = "", wb[96] = "";
    for (int fi = 0; fi < jlen(frames); fi++) {
        float frame = (float)jnum(jat(frames, fi), 1);
        s->frame_current = (int)frame;
        anim_evaluate_scene(s, frame);
        scene_update_world(s);
        scene_evaluate(s, -1);
        for (int i = 0; i < jlen(objs); i++) {
            const JV* o = jat(objs, i);
            int oi = bi_find_object(s, jstr(jget(o, "name")));
            // Blender 4.x does not evaluate what a hidden layer holds (its matrix reads as identity there)
            if (oi < 0 || (verts_too && !jbool(jget(o, "visible")))) continue;
            float d = bi_mat_diff(object_matrix(&s->objects[oi]), jat(jget(o, "samples"), fi));
            if (d > worst_obj) {
                worst_obj = d;
                snprintf(wo, sizeof wo, "%s quadro %g", s->objects[oi].name, frame);
            }
            const JV* bs = jget(o, "bone_samples");
            const Armature* a = object_armature_c(s, &s->objects[oi]);
            for (int b = 0; bs && a && b < jlen(bs); b++) {
                int bi = armature_find_bone(a, bs->keys[b]);
                if (bi < 0) continue;
                bones++;
                float bd = bi_mat_diff(a->bones[bi].pose, jat(bs->items[b], fi));
                if (bd > 1e-3f && getenv("TLENDER_BLEND_VERBOSE")) {
                    const JV* jm = jat(bs->items[b], fi);
                    mat4 pm = a->bones[bi].pose;
                    printf("    %s %s q%g: %.3g\n      T", tag, bs->keys[b], frame, bd);
                    for (int r = 0; r < 3; r++) printf(" [%.3f %.3f %.3f %.3f]", pm.m[r], pm.m[4 + r], pm.m[8 + r], pm.m[12 + r]);
                    printf("\n      B");
                    for (int r = 0; r < 3; r++)
                        printf(" [%.3f %.3f %.3f %.3f]", jnum(jat(jm, r * 4), 0), jnum(jat(jm, r * 4 + 1), 0), jnum(jat(jm, r * 4 + 2), 0),
                               jnum(jat(jm, r * 4 + 3), 0));
                    printf("\n");
                }
                if (bd > worst_bone) {
                    worst_bone = bd;
                    snprintf(wb, sizeof wb, "%s quadro %g", bs->keys[b], frame);
                }
            }
            const JV* vs = verts_too ? jat(jget(o, "vert_samples"), fi) : NULL;
            const Mesh* em = vs ? object_eval_mesh(s, &s->objects[oi]) : NULL;
            for (int v = 0; em && v < jlen(vs) && v < (int)em->vert_count; v++) {
                const JV* p = jat(vs, v);
                float d3 = fmaxf(fabsf(em->co[v].x - (float)jnum(jat(p, 0), 0)),
                                 fmaxf(fabsf(em->co[v].y - (float)jnum(jat(p, 1), 0)), fabsf(em->co[v].z - (float)jnum(jat(p, 2), 0))));
                worst_vert = fmaxf(worst_vert, d3);
                verts++;
            }
        }
    }
    CHECK(worst_obj < 1e-4f, "  %s: objetos nos quadros de amostra (pior %.2e: %s)", tag, worst_obj, wo);
    CHECK(worst_bone < 1e-4f, "  %s: %d poses de ossos nos quadros de amostra (pior %.2e: %s)", tag, bones, worst_bone, wb);
    if (verts_too) CHECK(worst_vert < 1e-4f, "  %s: %d vértices deformados nos quadros de amostra (pior %.2e)", tag, verts, worst_vert);
}

static float m6a_principled_in(const NodeTree* t, int p, const char* input, int k) {
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int i = 0; i < d->nin; i++)
        if (strcmp(d->in[i].name, input) == 0) return t->nodes[p].in[i][k];
    return -1e9f;
}

// The node linked into input `to_sock` of node `to` (-1 none)
static int m6a_link_from(const NodeTree* t, int to, int to_sock) {
    for (int l = 0; l < t->link_count; l++)
        if (t->links[l].to == to && t->links[l].to_sock == to_sock) return t->links[l].from;
    return -1;
}

static void m6a_bi_materials(const char* tag, const Scene* s, const JV* j) {
    const JV* mats = jget(j, "materials");
    int checked = 0;
    for (int m = 0; m < jlen(mats); m++) {
        const JV* jm = jat(mats, m);
        const char* name = jstr(jget(jm, "name"));
        int mi = bi_find_material(s, name);
        if (mi < 0) continue; // not used by an object of the scene
        const NodeTree* t = s->materials[mi].tree;
        int p = nodetree_surface_principled(t);
        CHECK(p >= 0, "  %s %s: Principled na saída", tag, name);
        if (p < 0) continue;
        checked++;
        bool mirror = jbool(jget(jm, "mirror")), transp = jbool(jget(jm, "use_transparency"));
        float har = jf(jm, "specular_hardness", 50);
        float rough = mirror ? 1.0f - jf(jm, "gloss_factor", 1) : powf(2.0f / (har + 2.0f), 0.25f);
        float alpha = jf(jm, "alpha", 1);
        bool ok = true;
        char bad[96] = "";
#define M6A_IN(input, k, want)                                                                                         \
    do {                                                                                                               \
        float got_ = m6a_principled_in(t, p, input, k), want_ = (want);                                                \
        if (fabsf(got_ - want_) > 1e-4f) {                                                                             \
            ok = false;                                                                                                \
            snprintf(bad, sizeof bad, "%s[%d] %.4f/%.4f", input, k, got_, want_);                                     \
        }                                                                                                              \
    } while (0)
        for (int k = 0; k < 3; k++) {
            M6A_IN("Base Color", k, jfi(jm, "diffuse_color", k));
            M6A_IN("Specular Tint", k, jfi(jm, "specular_color", k));
        }
        M6A_IN("Specular IOR Level", 0, fminf(1.0f, jf(jm, "specular_intensity", 0.5f)));
        M6A_IN("Roughness", 0, rough);
        M6A_IN("Metallic", 0, mirror ? jf(jm, "reflect_factor", 0) : 0.0f);
        // the test's glass is raytraced (BI_Vidro): transmission and IOR; no material uses Z transparency
        M6A_IN("Transmission Weight", 0, transp && alpha < 1.0f ? 1.0f - alpha : 0.0f);
        if (transp && alpha < 1.0f) M6A_IN("IOR", 0, jf(jm, "ior", 1.45f));
        M6A_IN("Emission Strength", 0, jf(jm, "emit", 0));
        if (jf(jm, "emit", 0) > 0.0f)
            for (int k = 0; k < 3; k++) M6A_IN("Emission Color", k, jfi(jm, "diffuse_color", k));
#undef M6A_IN
        CHECK(ok, "  %s %s: Principled aproximado do Blender Internal (%s)", tag, name, bad);
        // Image texture slots mapped to the color: an Image Texture into the Base Color (directly: factor 1, Mix)
        const JV* texs = jget(jm, "textures");
        int images = 0;
        for (int k = 0; k < jlen(texs); k++)
            if (strcmp(jstr(jget(jat(texs, k), "type")), "IMAGE") == 0 && jbool(jget(jat(texs, k), "color_diffuse"))) images++;
        if (images) {
            int from = m6a_link_from(t, p, 0);
            bool img_ok = from >= 0 && t->nodes[from].type == NODE_TEX_IMAGE;
            char want[600];
            snprintf(want, sizeof want, "%s/tests/data/blend/textures/checker.png", TLENDER_SOURCE_DIR);
            CHECK(img_ok && bi_same_path(t->nodes[from].image, want) && t->nodes[from].prop[2] == IMAGE_COLORSPACE_SRGB,
                  "  %s %s: textura de imagem na Cor base (%s)", tag, name, img_ok ? t->nodes[from].image : "-");
            // the slot uses the UV map: the node's implicit UV (nothing linked into Vector)
            CHECK(img_ok && m6a_link_from(t, from, 0) < 0, "  %s %s: a textura lê o mapa UV", tag, name);
        } else {
            CHECK(m6a_link_from(t, p, 0) < 0, "  %s %s: Cor base sem ligação", tag, name);
        }
        SvmCompiled cc;
        svm_compile_material(s->materials[mi].tree, &cc, true);
        CHECK(cc.ok, "  %s %s: compila (%s)", tag, name, cc.error);
        svm_compiled_free(&cc);
    }
    CHECK(checked >= 5, "  %s: %d materiais do Blender Internal conferidos", tag, checked);
}

static void m6a_repo_file(const char* name) {
    char path[600], jpath[600], j279[600], tag[64];
    snprintf(path, sizeof path, "%s/tests/data/blend/v279/%s.blend", TLENDER_SOURCE_DIR, name);
    snprintf(jpath, sizeof jpath, "%s/tests/data/blend/v279/%s.json", TLENDER_SOURCE_DIR, name);
    snprintf(j279, sizeof j279, "%s/tests/data/blend/v279/%s.279.json", TLENDER_SOURCE_DIR, name);
    snprintf(tag, sizeof tag, "2.79 %s", name);
    printf("  %s\n", path);
    BlendFileInfo info;
    char err[512] = "";
    CHECK(blend_probe(path, &info, err, sizeof err) && info.version == 279 && strcmp(info.label, "Blender 2.79") == 0 &&
              info.supported && strstr(info.note, "2.7x"),
          "  %s: probe %d '%s' (%s)", tag, info.version, info.label, info.note);
    // Against Blender 4.5's reading of the file
    bi_test_scene_file(path, jpath, tag, true);
    JV* j = j_load(j279);
    CHECK(j != NULL, "  %s: %s", tag, j279);
    if (!j) return;
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (!bi_import(&s, path, false, &imp)) {
        j_free(j);
        return;
    }
    // Layers: one "Collection N" per layer in use with the objects of that layer; the layers the scene did not show
    // disabled in viewports and renders (Blender 2.80's conversion)
    const JV* objs = jget(j, "objects");
    const JV* shown = jget(j, "layers");
    unsigned used = 0, scene_lay = 0;
    for (int k = 0; k < jlen(shown); k++) scene_lay |= 1u << (int)jnum(jat(shown, k), 0);
    for (int i = 0; i < jlen(objs); i++)
        for (int k = 0; k < jlen(jget(jat(objs, i), "layers")); k++) used |= 1u << (int)jnum(jat(jget(jat(objs, i), "layers"), k), 0);
    int layers = 0;
    bool links_ok = true, hide_ok = true;
    for (int l = 0; l < 20; l++) {
        if (!(used & (1u << l))) continue;
        layers++;
        char cname[32];
        snprintf(cname, sizeof cname, "Collection %d", l + 1);
        int k = scene_coll_find(&s, cname);
        if (k <= 0) {
            links_ok = false;
            continue;
        }
        bool hidden = !(scene_lay & (1u << l));
        if (s.colls.items[k].hide_viewport != hidden || s.colls.items[k].hide_render != hidden || s.colls.items[k].exclude ||
            s.colls.items[k].parent != 0)
            hide_ok = false;
        for (int i = 0; i < jlen(objs); i++) {
            const JV* o = jat(objs, i);
            bool on = false;
            for (int q = 0; q < jlen(jget(o, "layers")); q++) on |= (int)jnum(jat(jget(o, "layers"), q), 0) == l;
            int oi = bi_find_object(&s, jstr(jget(o, "name")));
            if (oi < 0 || scene_coll_has(&s, k, oi) != on) links_ok = false;
        }
    }
    CHECK(imp.legacy_layers == layers && links_ok, "  %s: %d camadas viraram coleções com os objetos de cada uma", tag, layers);
    CHECK(hide_ok, "  %s: camadas que a cena não mostrava desligadas na vista e no render", tag);
    // Groups: a collection each, excluded, with the group's objects and its offset
    const JV* groups = jget(j, "groups");
    bool groups_ok = imp.legacy_groups == jlen(groups);
    for (int g = 0; g < jlen(groups); g++) {
        const JV* jg = jat(groups, g);
        int k = scene_coll_find(&s, jstr(jget(jg, "name")));
        if (k <= 0 || !s.colls.items[k].exclude) {
            groups_ok = false;
            continue;
        }
        const JV* gobs = jget(jg, "objects");
        for (int i = 0; i < jlen(gobs); i++) {
            int oi = bi_find_object(&s, jstr(jat(gobs, i)));
            if (oi < 0 || !scene_coll_has(&s, k, oi)) groups_ok = false;
        }
        vec3 off = s.colls.items[k].instance_offset;
        if (fabsf(off.x - jfi(jg, "dupli_offset", 0)) > 1e-5f || fabsf(off.y - jfi(jg, "dupli_offset", 1)) > 1e-5f ||
            fabsf(off.z - jfi(jg, "dupli_offset", 2)) > 1e-5f)
            groups_ok = false;
    }
    CHECK(groups_ok, "  %s: %d grupos viraram coleções excluídas (objetos e deslocamento)", tag, jlen(groups));
    if (jlen(groups)) { // the objects of a group are still shown by their layers
        int esfera = bi_find_object(&s, "Esfera");
        CHECK(esfera >= 0 && s.objects[esfera].visible, "  %s: objeto de um grupo continua visível pela camada", tag);
    }
    if (strcmp(jstr(jget(j, "engine")), "BLENDER_RENDER") == 0) {
        m6a_bi_materials(tag, &s, j);
        CHECK(imp.legacy_bi_images == 1 && imp.legacy_textures == 1, "  %s: 1 textura de imagem convertida, 1 procedural descartada (%d, %d)",
              tag, imp.legacy_bi_images, imp.legacy_textures);
    }
    char rep[4096];
    blend_import_report(&imp, rep, sizeof rep);
    CHECK(strstr(rep, "2.7x") != NULL, "  %s: o relatório diz o que veio do 2.7x (%s)", tag, rep);
    char t2[96];
    snprintf(t2, sizeof t2, "%s (Blender 2.79)", tag);
    m6a_eval(t2, &s, j, false);
    JV* j45 = j_load(jpath);
    snprintf(t2, sizeof t2, "%s (Blender 4.5)", tag);
    if (j45) m6a_eval(t2, &s, j45, true);
    j_free(j45);
    // Appending it again: the first copy stays, the names get .001 (the layer collections too)
    int before = s.object_count, colls = s.colls.count;
    BlendImport imp2;
    if (bi_import(&s, path, true, &imp2)) {
        CHECK(s.object_count == before + imp2.objects && s.colls.count > colls && scene_coll_find(&s, "Collection 1.001") > 0,
              "  %s: anexado de novo (%d + %d objetos, %d coleções)", tag, before, imp2.objects, s.colls.count);
        blend_import_free(&imp2);
    }
    blend_import_free(&imp);
    scene_clear(&s);
    j_free(j);
}

// The same 2.79 files opened and saved by Blender 2.80, 2.83, 2.93, 3.0 and 3.6 (tools/resave_blend.py, gzip): the
// 2.8x-3.x layout (collections, lights, Principled v1, MVert meshes) against Blender 4.5's reading of each copy, the
// evaluation at the sample frames too.
static void m6a_resaved(const char* dir, const char* name) {
    char path[600], jpath[600], tag[64];
    snprintf(path, sizeof path, "%s/tests/data/blend/%s/%s.blend", TLENDER_SOURCE_DIR, dir, name);
    snprintf(jpath, sizeof jpath, "%s/tests/data/blend/%s/%s.json", TLENDER_SOURCE_DIR, dir, name);
    snprintf(tag, sizeof tag, "%s %s", dir, name);
    BlendFileInfo info;
    char err[512] = "";
    int want = atoi(dir + 1);
    CHECK(blend_probe(path, &info, err, sizeof err) && info.version == want && info.supported && info.compressed,
          "  %s: probe %d (%s)", tag, info.version, err);
    bi_test_scene_file(path, jpath, tag, true);
    JV* j = j_load(jpath);
    Scene s;
    scene_init_empty(&s);
    BlendImport imp;
    if (j && bi_import(&s, path, false, &imp)) {
        m6a_eval(tag, &s, j, true);
        blend_import_free(&imp);
    }
    scene_clear(&s);
    j_free(j);
}

static void test_blend_legacy(int argc, char** argv) {
    printf("M6a: .blend do Blender 2.7x\n");
    if (argc > 0) {
        for (int i = 0; i < argc; i++) m6a_one(argv[i]);
        return;
    }
    static const char* const repo[] = { "cycles", "bi", "rig" }; // sugestão #83: files of Blender 2.79b itself
    for (int i = 0; i < 3; i++) m6a_repo_file(repo[i]);
    static const char* const resaved[] = { "v280", "v283", "v293", "v300", "v306" };
    for (int i = 0; i < 5; i++) {
        m6a_resaved(resaved[i], "cycles");
        m6a_resaved(resaved[i], "rig");
    }
    int found = 0;
    static char m6a_list_env[4096]; // UTF-8 (paths with accents)
    const char* m6a_list = tl_getenv_utf8("TLENDER_M6A_FILES", m6a_list_env, sizeof m6a_list_env) ? m6a_list_env : NULL;
    for (const char* p = m6a_list ? m6a_list : ""; *p;) {
        const char* end = strchr(p, ';');
        size_t n = end ? (size_t)(end - p) : strlen(p);
        char one[1024];
        snprintf(one, sizeof one, "%.*s", (int)(n < sizeof one ? n : sizeof one - 1), p);
        p += n + (end ? 1 : 0);
        if (!one[0]) continue;
        FILE* f = tl_fopen(one, "rb");
        if (!f) {
            printf("  %s: não está nesta máquina: pulado\n", one);
            continue;
        }
        fclose(f);
        found++;
        m6a_one(one);
    }
    if (!found) printf("  nenhum .blend 2.7x nesta máquina: só o teste do aviso\n");
}

// M6b (mode "blend-links-solo"): tests/data/blend_links/cena_solo.blend (tools/gen_blend_link_solo_tests.py, Blender
// 5.3; the values Blender saw in cena_solo.txt): a material linked by itself in a local cube's slot, an action linked by
// itself on a local cube, and a library override whose rig is not the mesh's parent (only its Armature modifier). Each
// one opens as in Blender, and saves: through the .tlend and through the exported .blend (now local data) it comes back.
static int m6b_find(const Scene* s, const char* name) {
    for (int i = 0; i < s->object_count; i++)
        if (!strcmp(s->objects[i].name, name)) return i;
    return -1;
}

static bool m6b_metal(const Scene* s, int ob, float* rgb) {
    if (ob < 0 || s->objects[ob].slot_count < 1) return false;
    int mi = s->objects[ob].mat_slots[0];
    if (mi < 0 || mi >= s->material_count || strncmp(s->materials[mi].name, "Metal", 5) != 0) return false;
    const NodeTree* t = s->materials[mi].tree;
    const NodeDef* d = node_def(NODE_BSDF_PRINCIPLED);
    for (int n = 0; t && d && n < t->node_count; n++) {
        if (t->nodes[n].type != NODE_BSDF_PRINCIPLED) continue;
        for (int k = 0; k < d->nin; k++)
            if (!strcmp(d->in[k].name, "Base Color")) {
                memcpy(rgb, t->nodes[n].in[k], sizeof(float) * 3);
                return true;
            }
    }
    return false;
}

// The three cases in a scene: the material, the action at frame 21, the override's deformation. what: "aberta"...
static void m6b_check(Scene* s, const char* what, double ref_top[3], double ref_z21) {
    int caixa = m6b_find(s, "Caixa"), salt = m6b_find(s, "Saltador"), corpo = m6b_find(s, "CorpoB"), rig = m6b_find(s, "RigB");
    float rgb[3] = { 0, 0, 0 };
    bool mat = m6b_metal(s, caixa, rgb);
    CHECK(mat && fabsf(rgb[0] - 0.9f) < 1e-4f && fabsf(rgb[1] - 0.1f) < 1e-4f && fabsf(rgb[2] - 0.1f) < 1e-4f,
          "%s: o material Metal (linkado sozinho) na Caixa, base (%.2f %.2f %.2f)", what, rgb[0], rgb[1], rgb[2]);
    bool act = salt >= 0 && s->objects[salt].layer_action[0] >= 0;
    float z = 0.0f;
    if (act) {
        s->frame_current = 21;
        anim_evaluate_scene(s, 21.0f);
        z = s->objects[salt].loc.z;
    }
    CHECK(act && fabsf(z - (float)ref_z21) < 1e-4f, "%s: a action Pulo (linkada sozinha) no Saltador: z %.4f no quadro 21 (Blender %.4f)",
          what, z, ref_z21);
    bool skinned = corpo >= 0 && rig >= 0 && s->objects[corpo].type == OBJ_MESH && s->objects[corpo].deform_armature == rig &&
                   s->objects[corpo].parent < 0;
    CHECK(skinned, "%s: o CorpoB (sem pai) deformado pelo RigB do override pelo modificador", what);
    if (skinned) {
        scene_evaluate(s, -1);
        const Mesh* m = object_eval_mesh(s, &s->objects[corpo]);
        mat4 w = object_matrix(&s->objects[corpo]);
        double best = 1e9;
        for (uint32_t v = 0; m && v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            double d = fabs(p.x - ref_top[0]) + fabs(p.y - ref_top[1]) + fabs(p.z - ref_top[2]);
            if (d < best) best = d;
        }
        CHECK(best < 2e-3, "%s: vértice do topo como no Blender (%.4f %.4f %.4f), distância %.5f", what, ref_top[0], ref_top[1],
              ref_top[2], best);
    }
}

static void test_blend_links_solo(void) {
    printf("M6b: material e action linkados sozinhos, override sem pai armature\n");
    char path[700], txt[700], tl[700], bl[700];
    snprintf(path, sizeof path, "%s/tests/data/blend_links/cena_solo.blend", TLENDER_SOURCE_DIR);
    snprintf(txt, sizeof txt, "%s/tests/data/blend_links/cena_solo.txt", TLENDER_SOURCE_DIR);
    double top[3] = { 0, 0, 0 }, z21 = 0.0;
    FILE* f = tl_fopen(txt, "rb");
    CHECK(f != NULL, "valores do Blender (%s)", txt);
    if (!f) return;
    char line[256];
    while (fgets(line, sizeof line, f)) {
        sscanf(line, "top %lf %lf %lf", &top[0], &top[1], &top[2]);
        sscanf(line, "saltador_z_21 %lf", &z21);
    }
    fclose(f);
    static Scene s;
    scene_init_empty(&s);
    BlendImportOptions o;
    blend_import_options_default(&o);
    o.append = false;
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
    CHECK(ok && imp.linked_materials == 1 && imp.linked_actions == 1 && imp.missing_libraries == 0,
          "cena aberta: %d material e %d action das bibliotecas, %d faltando (%s)", imp.linked_materials, imp.linked_actions,
          imp.missing_libraries, err);
    if (!ok) return;
    char rep[2048];
    blend_import_report(&imp, rep, sizeof rep);
    CHECK(strstr(rep, "biblioteca") != NULL, "o relatório diz o que veio das bibliotecas: %s", rep);
    blend_import_free(&imp);
    m6b_check(&s, "aberta", top, z21);
    // saved as .tlend and opened again
    snprintf(tl, sizeof tl, "m6b_solo.tlend");
    View3D v;
    view3d_init(&v);
    ok = scene_save_file(&s, &v, tl, err, sizeof err);
    static Scene t;
    ok = ok && scene_load_file(&t, &v, tl, err, sizeof err);
    CHECK(ok, ".tlend salvo e aberto (%s)", err);
    if (ok) {
        m6b_check(&t, ".tlend", top, z21);
        scene_clear(&t);
    }
    // exported to .blend (the linked data is local now) and imported again
    snprintf(bl, sizeof bl, "m6b_solo.blend");
    BlendExportReport er;
    ok = blend_export_file(&s, bl, NULL, &er, err, sizeof err);
    CHECK(ok, ".blend exportado (%s)", err);
    if (ok) {
        scene_init_empty(&t);
        ok = blend_import_file(&t, bl, &o, &imp, err, sizeof err);
        CHECK(ok && imp.linked_materials == 0 && imp.linked_actions == 0, ".blend exportado aberto, sem links (%s)", err);
        if (ok) {
            blend_import_free(&imp);
            m6b_check(&t, ".blend exportado", top, z21);
        }
        scene_clear(&t);
    }
    scene_clear(&s);
}

// M6d (mode "import-cancel"): an import cancelled in the middle (the busy task's cancel button, pressed by the pump at a
// chosen step, as the app's notice or Esc do) leaves the scene as it was: the .blend importer at its first, middle and
// last step, an interchange format (glTF, through io_import_finish) and opening a .tlend; twenty cancels in a row do
// not grow the process (its private bytes: nothing leaks); the .blend export reports its steps (the bar).
static struct {
    int pumps, cancel_at, task;
} g_m6d;

static void m6d_pump(void* user) {
    (void)user;
    if (++g_m6d.pumps == g_m6d.cancel_at) task_request_cancel(g_m6d.task);
}

typedef struct M6dCall {
    Scene* s;
    const char* path;
    int kind; // 0 .blend import, 1 glTF import, 2 .tlend open, 3 .blend export
    char err[256];
} M6dCall;

static bool m6d_run(M6dCall* c) {
    c->err[0] = '\0';
    if (c->kind == 0) {
        BlendImportOptions opt;
        blend_import_options_default(&opt);
        opt.append = true;
        BlendImport imp;
        bool ok = blend_import_file(c->s, c->path, &opt, &imp, c->err, sizeof c->err);
        if (ok) blend_import_free(&imp);
        return ok;
    }
    if (c->kind == 1) {
        const IoFormat* f = io_format(IO_FMT_GLTF);
        IoImportOptions o;
        io_format_defaults(f, &o, NULL);
        IoReport r;
        memset(&r, 0, sizeof r);
        return f && f->import_file(c->s, c->path, &o, &r, c->err, sizeof c->err);
    }
    if (c->kind == 2) {
        Scene* loaded = malloc(sizeof *loaded);
        View3D v;
        view3d_init(&v);
        bool ok = loaded && scene_load_file(loaded, &v, c->path, c->err, sizeof c->err);
        if (ok) scene_clear(loaded);
        free(loaded);
        return ok;
    }
    BlendExportReport rep;
    return blend_export_file(c->s, c->path, NULL, &rep, c->err, sizeof c->err);
}

// Runs the call under a busy task whose cancel is pressed at step n (0: never); *steps gets the steps it reported.
static bool m6d_busy(M6dCall* c, int n, int* steps) {
    g_m6d.pumps = 0;
    g_m6d.cancel_at = n;
    g_m6d.task = task_begin("m6d", TASK_CANCELLABLE);
    task_busy_begin(g_m6d.task, m6d_pump, NULL);
    bool ok = m6d_run(c);
    task_busy_end();
    task_end(g_m6d.task);
    if (steps) *steps = g_m6d.pumps;
    return ok;
}

static unsigned m6d_sig(const Scene* s) {
    unsigned h = 2166136261u;
    for (int i = 0; i < s->object_count; i++)
        for (const char* p = s->objects[i].name; *p; p++) h = (h ^ (unsigned char)*p) * 16777619u;
    int meshes = 0;
    for (int i = 0; i < s->mesh_cap; i++) meshes += s->meshes[i].used;
    return h ^ (unsigned)s->object_count * 31u ^ (unsigned)s->material_count * 131u ^ (unsigned)meshes * 7919u ^
           (unsigned)s->colls.count * 104729u;
}

// The three cancel points of a kind of call (first, middle, last step) against a scene with one object.
static void m6d_cancels(const char* what, M6dCall* c, Scene* s) {
    int steps = 0;
    unsigned sig = m6d_sig(s);
    int before = s->object_count;
    bool ok = m6d_busy(c, 0, &steps);
    CHECK(ok && steps >= 2, "%s inteiro: %d passos (%s)", what, steps, c->err);
    if (!ok || steps < 2) return;
    if (c->kind != 2) { // the whole import went in: back to the scene before it
        CHECK(s->object_count > before, "%s inteiro trouxe objetos (%d -> %d)", what, before, s->object_count);
        scene_clear(s);
        scene_init_empty(s);
        scene_new_object(s, OBJ_EMPTY, "Antes", v3(0, 0, 0));
        sig = m6d_sig(s);
        before = s->object_count;
    }
    // the last point: the formats' last step is the evaluation after the merge (too late to cancel: the import is in)
    int last = c->kind == 1 ? steps - 1 : steps;
    int at[3] = { 1, steps / 2 > 1 ? steps / 2 : 1, last };
    for (int k = 0; k < 3; k++) {
        ok = m6d_busy(c, at[k], NULL);
        CHECK(!ok && strstr(c->err, "cancelada") && s->object_count == before && m6d_sig(s) == sig,
              "%s cancelado no passo %d de %d: cena como estava (%d objetos; \"%s\")", what, at[k], steps, s->object_count, c->err);
    }
}

static void test_import_cancel(void) {
    printf("M6d: cancelar importação e abertura, barra na exportação\n");
    char blend[700], gltf[700];
    snprintf(blend, sizeof blend, "%s/tests/data/blend/v503/scene.blend", TLENDER_SOURCE_DIR);
    snprintf(gltf, sizeof gltf, "%s/tests/data/gltf/v501/scene.glb", TLENDER_SOURCE_DIR);
    static Scene s;
    scene_init_empty(&s);
    scene_new_object(&s, OBJ_EMPTY, "Antes", v3(0, 0, 0));
    M6dCall c = { &s, blend, 0, "" };
    m6d_cancels(".blend", &c, &s);
    M6dCall g = { &s, gltf, 1, "" };
    m6d_cancels("glTF", &g, &s);
    // .tlend: the imported scene saved, then opened (into its own scene: a cancel keeps the open one)
    static Scene big;
    scene_init_empty(&big);
    M6dCall imp = { &big, blend, 0, "" };
    bool ok = m6d_run(&imp);
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    ok = ok && scene_save_file(&big, &v, "m6d_open.tlend", err, sizeof err);
    CHECK(ok, ".tlend de teste gravado (%s)", err);
    if (ok) {
        M6dCall t = { &s, "m6d_open.tlend", 2, "" };
        m6d_cancels(".tlend aberto", &t, &s);
    }
    // repeated cancels in the middle of a .blend import: the process does not grow
    int steps = 0;
    m6d_busy(&c, 0, &steps);
    scene_clear(&s);
    scene_init_empty(&s);
    scene_new_object(&s, OBJ_EMPTY, "Antes", v3(0, 0, 0));
    for (int r = 0; r < 3; r++) m6d_busy(&c, steps / 2, NULL); // warm-up (caches, the pool)
    double m0 = tl_process_memory_mb();
    for (int r = 0; r < 20; r++) m6d_busy(&c, steps / 2, NULL);
    double m1 = tl_process_memory_mb();
    CHECK(m0 > 0.0 && m1 - m0 < 4.0, "20 cancelamentos seguidos: memória privada %.1f -> %.1f MB", m0, m1);
    printf("  20 cancelamentos: memória privada %.1f -> %.1f MB\n", m0, m1);
    // the export's bar: steps through the objects and the write
    M6dCall e = { &big, "m6d_export.blend", 3, "" };
    ok = m6d_busy(&e, 0, &steps);
    CHECK(ok && steps >= 4, "exportar .blend: %d passos na barra (%s)", steps, e.err);
    scene_clear(&big);
    scene_clear(&s);
}

// M6e (mode "golden" [out_dir]): the golden files (GOLDEN below, from tests/data) go Tlender -> .blend -> Tlender and
// Tlender -> each interchange format -> Tlender; the scene that comes back is compared with the one that went: the
// visible mesh objects evaluated in the world (how many, triangles, the bounds of every vertex and their mean), and the
// materials the meshes use (by name, in the formats that keep them). With out_dir, the .blend saved by Tlender of each
// golden file is left there as <name>.blend for the render comparison in Blender (tools/golden_run.ps1).
typedef struct GoldSig {
    int meshes;
    uint64_t tris;
    double lo[3], hi[3], mean[3];
    uint64_t verts;
    char mats[2048]; // names of the materials the meshes use, "|a|b|"
} GoldSig;

// hidden: the hidden objects count too (the formats that do not keep visibility write them, as Blender's do).
static void gold_sig(Scene* s, GoldSig* g, int frame, bool hidden) {
    memset(g, 0, sizeof *g);
    for (int k = 0; k < 3; k++) g->lo[k] = 1e30, g->hi[k] = -1e30;
    s->frame_current = frame;
    rig_invalidate(s);
    anim_evaluate_scene(s, (float)frame);
    scene_update_world(s);
    scene_evaluate(s, -1);
    double sum[3] = { 0, 0, 0 };
    for (int i = 0; i < s->object_count; i++) {
        const Object* o = &s->objects[i];
        if ((!o->visible && !hidden) || !object_has_mesh(o)) continue;
        if (o->type != OBJ_MESH && o->type != OBJ_CURVE) continue; // curves: the formats write their mesh
        const Mesh* m = o->type == OBJ_MESH ? object_eval_mesh(s, o) : (o->mesh >= 0 ? &s->meshes[o->mesh] : NULL);
        if (!m || !m->vert_count || !m->tri_count) continue;
        g->meshes++;
        g->tris += m->tri_count;
        mat4 w = object_matrix(o);
        for (uint32_t v = 0; v < m->vert_count; v++) {
            vec3 p = mat4_mul_point(w, m->co[v]);
            double c[3] = { p.x, p.y, p.z };
            for (int k = 0; k < 3; k++) {
                if (c[k] < g->lo[k]) g->lo[k] = c[k];
                if (c[k] > g->hi[k]) g->hi[k] = c[k];
                sum[k] += c[k];
            }
            g->verts++;
        }
        for (int k = 0; k < o->slot_count; k++) {
            int mi = o->mat_slots[k];
            if (mi < 0 || mi >= s->material_count) continue;
            char key[80];
            snprintf(key, sizeof key, "|%s|", s->materials[mi].name);
            if (!strstr(g->mats, key) && strlen(g->mats) + strlen(key) < sizeof g->mats)
                strcat(g->mats, g->mats[0] ? key + 1 : key);
        }
    }
    for (int k = 0; k < 3; k++) g->mean[k] = g->verts ? sum[k] / (double)g->verts : 0.0;
}

// The largest difference of the bounds (the mean of the vertices too when the vertex counts match: formats that split
// vertices by normals or UVs move it a little).
static double gold_dist(const GoldSig* a, const GoldSig* b) {
    double d = 0.0;
    for (int k = 0; k < 3; k++) {
        d = fmax(d, fabs(a->lo[k] - b->lo[k]));
        d = fmax(d, fabs(a->hi[k] - b->hi[k]));
        if (a->verts == b->verts) d = fmax(d, fabs(a->mean[k] - b->mean[k]));
    }
    return d;
}

// Materials of a missing from b ("" when none), comma separated.
static void gold_missing_mats(const GoldSig* a, const GoldSig* b, char* out, size_t cap) {
    out[0] = '\0';
    char tmp[2048];
    snprintf(tmp, sizeof tmp, "%s", a->mats);
    for (char* p = strtok(tmp, "|"); p; p = strtok(NULL, "|")) {
        char key[80];
        snprintf(key, sizeof key, "|%s|", p);
        bool found = strstr(b->mats, key) != NULL;
        if (!found) { // a format may add a suffix (".001") when names repeat
            size_t n = strlen(p);
            for (const char* q = strstr(b->mats, p); q && !found; q = strstr(q + 1, p))
                found = q > b->mats && q[-1] == '|' && (q[n] == '|' || q[n] == '.');
        }
        if (!found && strlen(out) + strlen(p) + 3 < cap) {
            if (out[0]) strcat(out, ", ");
            strcat(out, p);
        }
    }
}

typedef struct GoldFormat {
    IoFormatId id;
    const char* ext;
    double tol;          // metres
    bool same_meshes;    // keeps one object per mesh object
    bool materials;      // keeps the materials' names
    bool visibility;     // keeps the hidden objects hidden (else they come back visible)
    bool skinned;        // writes armatures as skins (bones straight: B-Bones' curvature is lost, as in Blender's)
    bool drops_degenerate; // the importer drops zero-area triangles (STL welds, as Blender's)
} GoldFormat;

static const GoldFormat GOLD_FORMATS[] = {
    { IO_FMT_BLEND, "blend", 1e-4, true, true, true, false, false },
    { IO_FMT_FBX, "fbx", 1e-3, true, true, true, true, false },
    { IO_FMT_GLTF, "glb", 1e-4, true, true, false, true, false },
    { IO_FMT_USD, "usdc", 1e-4, true, true, true, true, false },
    { IO_FMT_ABC, "abc", 1e-4, true, false, true, false, false },
    { IO_FMT_OBJ, "obj", 1e-4, true, true, false, false, false },
    { IO_FMT_PLY, "ply", 1e-4, false, false, false, false, false },
    { IO_FMT_STL, "stl", 1e-4, false, false, false, false, true },
};

static const char* const GOLDEN[] = {
    "blend/cube_default.blend", "blend/primitives.blend", "blend/animation.blend", "blend/v503/scene.blend",
    "blend/v503/rig.blend", "blend_materials/v503/materials.blend",
};
// Files with B-Bones (segments > 1): a skinned format straightens them (measured: 8 mm on rig.blend's frame 12)
static bool gold_bbones(const char* name) { return strstr(name, "rig.blend") != NULL; }
#define GOLD_BBONE_TOL 1e-2

static bool gold_import(Scene* s, const GoldFormat* gf, const char* path, char* err, size_t cap) {
    scene_init_empty(s);
    if (gf->id == IO_FMT_BLEND) {
        BlendImportOptions o;
        blend_import_options_default(&o);
        o.append = false;
        o.textures_dir = "golden_tmp/textures"; // packed images: not next to the golden file (the repository)
        BlendImport imp;
        if (!blend_import_file(s, path, &o, &imp, err, cap)) return false;
        blend_import_free(&imp);
        return true;
    }
    const IoFormat* f = io_format(gf->id);
    IoImportOptions o;
    io_format_defaults(f, &o, NULL);
    IoReport r;
    memset(&r, 0, sizeof r);
    return f && f->import_file && f->import_file(s, path, &o, &r, err, cap);
}

static bool gold_export(Scene* s, const GoldFormat* gf, const char* path, char* err, size_t cap) {
    if (gf->id == IO_FMT_BLEND) {
        BlendExportReport rep;
        return blend_export_file(s, path, NULL, &rep, err, cap);
    }
    const IoFormat* f = io_format(gf->id);
    IoExportOptions o;
    io_format_defaults(f, NULL, &o);
    IoReport r;
    memset(&r, 0, sizeof r);
    return f && f->export_file && f->export_file(s, path, &o, &r, err, cap);
}

static void test_golden(const char* out_dir) {
    printf("M6e: arquivos dourados (ida e volta pelo .blend e pelos formatos de troca)\n");
    if (out_dir) tl_make_dirs(out_dir);
    tl_make_dirs("golden_tmp");
    for (size_t g = 0; g < sizeof GOLDEN / sizeof GOLDEN[0]; g++) {
        char src[700], err[256] = "";
        snprintf(src, sizeof src, "%s/tests/data/%s", TLENDER_SOURCE_DIR, GOLDEN[g]);
        static Scene s, t;
        bool ok = gold_import(&s, &GOLD_FORMATS[0], src, err, sizeof err);
        CHECK(ok, "%s aberto (%s)", GOLDEN[g], err);
        if (!ok) {
            scene_clear(&s);
            continue;
        }
        GoldSig a, ah;
        int frame = s.frame_current;
        gold_sig(&s, &ah, frame, true);
        gold_sig(&s, &a, frame, false);
        printf("  %s: %d malhas, %llu triângulos, materiais %s\n", GOLDEN[g], a.meshes, (unsigned long long)a.tris, a.mats);
        char base[128];
        const char* slash = strrchr(GOLDEN[g], '/');
        snprintf(base, sizeof base, "%s", slash ? slash + 1 : GOLDEN[g]);
        char* dot = strrchr(base, '.');
        if (dot) *dot = '\0';
        if (strstr(GOLDEN[g], "v503/") && strncmp(GOLDEN[g], "blend/", 6) == 0) { // scene / rig of 5.3: name them apart
            char tmp[128];
            snprintf(tmp, sizeof tmp, "v503_%s", base);
            snprintf(base, sizeof base, "%s", tmp);
        }
        for (size_t f = 0; f < sizeof GOLD_FORMATS / sizeof GOLD_FORMATS[0]; f++) {
            const GoldFormat* gf = &GOLD_FORMATS[f];
            char path[900];
            if (gf->id == IO_FMT_BLEND && out_dir) snprintf(path, sizeof path, "%s/%s.blend", out_dir, base);
            else snprintf(path, sizeof path, "golden_tmp/%s.%s", base, gf->ext);
            ok = gold_export(&s, gf, path, err, sizeof err);
            CHECK(ok, "  %s -> %s exportado (%s)", base, gf->ext, err);
            if (!ok) continue;
            ok = gold_import(&t, gf, path, err, sizeof err);
            CHECK(ok, "  %s -> %s -> Tlender (%s)", base, gf->ext, err);
            if (ok) {
                GoldSig b;
                gold_sig(&t, &b, frame, false);
                const GoldSig* ref = gf->visibility ? &a : &ah;
                double d = gold_dist(ref, &b);
                char miss[512];
                gold_missing_mats(ref, &b, miss, sizeof miss);
                bool meshes_ok = !gf->same_meshes || ref->meshes == b.meshes;
                double tol = gf->skinned && gold_bbones(GOLDEN[g]) ? GOLD_BBONE_TOL : gf->tol;
                bool tris_ok = ref->tris == b.tris ||
                               (gf->drops_degenerate && b.tris < ref->tris && ref->tris - b.tris <= ref->tris / 1000 + 2);
                CHECK(meshes_ok && tris_ok && d <= tol && (!gf->materials || !miss[0]),
                      "  %s -> %s -> Tlender: %d/%d malhas, %llu/%llu triângulos, diferença %.2g m (limite %.0e)%s%s", base,
                      gf->ext, b.meshes, ref->meshes, (unsigned long long)b.tris, (unsigned long long)ref->tris, d, tol,
                      miss[0] && gf->materials ? ", materiais faltando: " : "", gf->materials ? miss : "");
                if (getenv("TLENDER_GOLDEN_VERBOSE"))
                    printf("    %-6s %d/%d malhas, %llu/%llu tri, dif %.3g%s%s\n", gf->ext, b.meshes, ref->meshes,
                           (unsigned long long)b.tris, (unsigned long long)ref->tris, d, miss[0] ? ", sem: " : "", miss);
            }
            scene_clear(&t);
        }
        scene_clear(&s);
    }
}

// A8 (mode "blend-a8" [files...]): opening heavy .blend files faster (the zstd frames decompressed on every core, the
// folders a missing image is looked for in listed once per import, an extracted image of another size not read back).
// Each file is imported with the old paths (TLENDER_A8_OFF=1) and the new ones, alternately, three times each: the
// fastest of each is printed, and the scenes saved as .tlend are the same byte for byte. Without arguments: two files
// of tests/data (zstd, packed and missing images) and the user's heavy files on this machine (TLENDER_A8_FILES,
// separated by ";"; skipped when missing).

static double a8_import(const char* path, bool old_paths, const char* save_to, bool* ok) {
    if (old_paths) _putenv("TLENDER_A8_OFF=1");
    else _putenv("TLENDER_A8_OFF=");
    static Scene s;
    scene_init_empty(&s);
    BlendImportOptions o;
    blend_import_options_default(&o);
    o.append = false;
    o.textures_dir = "a8_tmp/textures";
    BlendImport imp;
    char err[256] = "";
    double t0 = tl_time_seconds();
    *ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
    double t = tl_time_seconds() - t0;
    if (*ok) blend_import_free(&imp);
    else printf("    erro: %s\n", err);
    if (*ok && save_to) {
        View3D v;
        view3d_init(&v);
        *ok = scene_save_file(&s, &v, save_to, err, sizeof err);
    }
    scene_clear(&s);
    _putenv("TLENDER_A8_OFF=");
    return t;
}

static bool a8_same_files(const char* a, const char* b) {
    size_t na = 0, nb = 0;
    char* x = f4_read(a, &na);
    char* y = f4_read(b, &nb);
    bool same = x && y && na == nb && memcmp(x, y, na) == 0;
    free(x);
    free(y);
    return same;
}

static void a8_one(const char* path) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) {
        printf("  %s: não está nesta máquina: pulado\n", path);
        return;
    }
    fclose(f);
    tl_make_dirs("a8_tmp");
    bool ok1 = false, ok2 = false;
    double best_old = 1e30, best_new = 1e30;
    for (int r = 0; r < 3; r++) {
        double t_old = a8_import(path, true, r == 0 ? "a8_tmp/antes.tlend" : NULL, &ok1);
        double t_new = a8_import(path, false, r == 0 ? "a8_tmp/depois.tlend" : NULL, &ok2);
        if (!ok1 || !ok2) break;
        if (t_old < best_old) best_old = t_old;
        if (t_new < best_new) best_new = t_new;
    }
    CHECK(ok1 && ok2, "%s importado dos dois jeitos", path);
    if (!ok1 || !ok2) return;
    printf("  %s: antes %.3f s, depois %.3f s (o menor de 3)\n", path, best_old, best_new);
    CHECK(a8_same_files("a8_tmp/antes.tlend", "a8_tmp/depois.tlend"), "%s: a cena (.tlend) é a mesma byte a byte", path);
}

static void test_blend_a8(int argc, char** argv) {
    printf("A8: .blend pesados mais rápidos\n");
    if (argc > 0) {
        for (int i = 0; i < argc; i++) a8_one(argv[i]);
        return;
    }
    char p[700];
    snprintf(p, sizeof p, "%s/tests/data/blend/primitives.blend", TLENDER_SOURCE_DIR);
    a8_one(p);
    snprintf(p, sizeof p, "%s/tests/data/blend_materials/v503/materials.blend", TLENDER_SOURCE_DIR);
    a8_one(p);
    static char a8_list_env[4096]; // UTF-8 (paths with accents)
    const char* a8_list = tl_getenv_utf8("TLENDER_A8_FILES", a8_list_env, sizeof a8_list_env) ? a8_list_env : NULL;
    for (const char* q = a8_list ? a8_list : ""; *q;) {
        const char* end = strchr(q, ';');
        size_t n = end ? (size_t)(end - q) : strlen(q);
        char one[1024];
        snprintf(one, sizeof one, "%.*s", (int)(n < sizeof one ? n : sizeof one - 1), q);
        q += n + (end ? 1 : 0);
        if (one[0]) a8_one(one);
    }
}

// M5d (mode "vse-meta"): meta and scene strips. tests/data/vse/meta_cena.blend (tools/gen_vse_meta_scene.py, Blender
// 5.3: a meta with two colors, a cross between them and a text; a scene strip through a camera and one through the
// sequencer) is imported as Blender saw it (meta_cena.txt); a frame inside the meta renders its strips; the edit goes
// through the .tlend and through the exported .blend and comes back the same. Make Meta / UnMeta on strips made here:
// the meta renders what the strips made, moving it moves them, separating puts them back where they show.
static const SeqStrip* m5d_find(const Sequencer* q, const char* name) {
    for (int i = 0; q && i < q->strip_count; i++)
        if (!strcmp(q->strips[i].name, name)) return &q->strips[i];
    return NULL;
}

// The edit of meta_cena.blend, as Blender listed it
static void m5d_check(const Scene* s, const char* what) {
    const Sequencer* q = s->seq;
    const SeqStrip* meta = m5d_find(q, "MetaStrip");
    const SeqStrip* cam = m5d_find(q, "CenaCam");
    const SeqStrip* seqs = m5d_find(q, "CenaSeq");
    bool ok_meta = meta && meta->type == SEQ_TYPE_META && meta->meta && meta->meta->strip_count == 4 && meta->channel == 1 &&
                   fabs(seq_strip_left(meta) - 1.0) < 1e-6 && fabs(seq_strip_right(meta) - 50.0) < 1e-6;
    CHECK(ok_meta, "%s: MetaStrip com 4 strips dentro, canal 1, quadros 1-50", what);
    if (ok_meta) {
        const Sequencer* m = meta->meta;
        const SeqStrip* az = m5d_find(m, "Azul");
        const SeqStrip* ve = m5d_find(m, "Verde");
        const SeqStrip* x = m5d_find(m, "Cruzar");
        const SeqStrip* t = m5d_find(m, "Titulo");
        double sh = seq_meta_shift(meta);
        CHECK(az && az->type == SEQ_TYPE_COLOR && fabs(az->vis.color[2] - 0.9f) < 1e-4f && fabs(seq_strip_left(az) + sh - 1.0) < 1e-6 &&
                  fabs(seq_strip_right(az) + sh - 31.0) < 1e-6,
              "%s: Azul dentro da meta (cor, quadros 1-31)", what);
        CHECK(ve && ve->type == SEQ_TYPE_COLOR && ve->channel == 2 && fabs(seq_strip_left(ve) + sh - 20.0) < 1e-6,
              "%s: Verde dentro da meta (canal 2, quadro 20)", what);
        CHECK(x && x->type == SEQ_TYPE_CROSS && x->vis.input1 >= 0 && x->vis.input2 >= 0 &&
                  !strcmp(m->strips[x->vis.input1].name, "Azul") && !strcmp(m->strips[x->vis.input2].name, "Verde"),
              "%s: Cruzar dentro da meta com as entradas Azul e Verde", what);
        CHECK(t && t->type == SEQ_TYPE_TEXT && !strcmp(t->vis.text, "Meta de teste"), "%s: Titulo dentro da meta", what);
    }
    CHECK(cam && cam->type == SEQ_TYPE_SCENE && !strcmp(cam->vis.camera, "CamLateral") && cam->vis.scene_input == 0 &&
              cam->channel == 6 && fabs(seq_strip_left(cam) - 61.0) < 1e-6 && fabs(seq_strip_right(cam) - 121.0) < 1e-6,
          "%s: CenaCam: strip de cena pela CamLateral, canal 6, quadros 61-121", what);
    CHECK(seqs && seqs->type == SEQ_TYPE_SCENE && !seqs->vis.camera[0] && seqs->vis.scene_input == 1,
          "%s: CenaSeq: strip de cena pelo sequenciador", what);
}

static void m5d_pixel(const Scene* s, double frame, int x, int y, float out[4]) {
    float* px = malloc(sizeof(float) * 160 * 90 * 4);
    SeqRenderOptions o = { 160, 90, 1.0f, true };
    seq_render_frame(s, frame, &o, px);
    memcpy(out, px + ((size_t)y * 160 + x) * 4, sizeof(float) * 4);
    free(px);
}

static void test_vse_meta(void) {
    printf("M5d: strips de meta e de cena\n");
    char path[700];
    snprintf(path, sizeof path, "%s/tests/data/vse/meta_cena.blend", TLENDER_SOURCE_DIR);
    static Scene s, t;
    scene_init_empty(&s);
    BlendImportOptions o;
    blend_import_options_default(&o);
    o.append = false;
    BlendImport imp;
    char err[256] = "";
    bool ok = blend_import_file(&s, path, &o, &imp, err, sizeof err);
    CHECK(ok, "meta_cena.blend importado (%s)", err);
    if (!ok) return;
    blend_import_free(&imp);
    m5d_check(&s, "importado");
    // frame 10 inside the meta: Azul under the title, a corner is Azul's color
    float c[4];
    m5d_pixel(&s, 10.0, 2, 2, c);
    CHECK(fabsf(c[0] - 0.1f) < 2e-3f && fabsf(c[1] - 0.2f) < 2e-3f && fabsf(c[2] - 0.9f) < 2e-3f && fabsf(c[3] - 1.0f) < 1e-3f,
          "quadro 10 dentro da meta: o canto tem a cor do Azul (%.3f %.3f %.3f %.3f)", c[0], c[1], c[2], c[3]);
    // .tlend
    View3D v;
    view3d_init(&v);
    ok = scene_save_file(&s, &v, "m5d_meta.tlend", err, sizeof err) && scene_load_file(&t, &v, "m5d_meta.tlend", err, sizeof err);
    CHECK(ok, ".tlend salvo e aberto (%s)", err);
    if (ok) {
        m5d_check(&t, ".tlend");
        float c2[4];
        m5d_pixel(&t, 10.0, 2, 2, c2);
        CHECK(fabsf(c2[2] - c[2]) < 1e-6f, ".tlend: o mesmo quadro 10");
        scene_clear(&t);
    }
    // .blend exported and imported again
    BlendExportReport er;
    ok = blend_export_file(&s, "m5d_meta.blend", NULL, &er, err, sizeof err);
    CHECK(ok, ".blend exportado (%s)", err);
    if (ok) {
        scene_init_empty(&t);
        ok = blend_import_file(&t, "m5d_meta.blend", &o, &imp, err, sizeof err);
        CHECK(ok, ".blend exportado aberto (%s)", err);
        if (ok) {
            blend_import_free(&imp);
            m5d_check(&t, ".blend exportado");
        }
        scene_clear(&t);
    }
    scene_clear(&s);

    // Make Meta / UnMeta
    scene_init_empty(&s);
    Sequencer* q = scene_sequencer(&s);
    int a = seq_strip_add_visual(q, SEQ_TYPE_COLOR, 1, 1.0, 20.0, "A");
    q->strips[a].vis.color[0] = 1.0f, q->strips[a].vis.color[1] = q->strips[a].vis.color[2] = 0.0f;
    int b = seq_strip_add_visual(q, SEQ_TYPE_COLOR, 2, 10.0, 20.0, "B");
    q->strips[b].vis.color[0] = q->strips[b].vis.color[1] = 0.0f, q->strips[b].vis.color[2] = 1.0f;
    int x = seq_effect_add(q, SEQ_TYPE_CROSS, a, b);
    float before[3][4];
    for (int k = 0; k < 3; k++) m5d_pixel(&s, 5.0 + 7.0 * k, 80, 45, before[k]);
    for (int k = 0; k < q->strip_count; k++) q->strips[k].select = true;
    int m = seq_meta_make(q);
    CHECK(x >= 0 && m >= 0 && q->strip_count == 1 && q->strips[m].meta && q->strips[m].meta->strip_count == 3,
          "Fazer meta: as 3 strips numa meta (%d strips no topo)", q->strip_count);
    float after[3][4];
    bool same = m >= 0;
    for (int k = 0; k < 3 && same; k++) {
        m5d_pixel(&s, 5.0 + 7.0 * k, 80, 45, after[k]);
        for (int ch = 0; ch < 4; ch++) same = same && fabsf(after[k][ch] - before[k][ch]) < 1e-5f;
    }
    CHECK(same, "a meta mostra o que as strips mostravam (quadros 5, 12, 19)");
    if (m >= 0) {
        q->strips[m].start += 10.0; // moving the meta moves its strips
        bool moved = true;
        for (int k = 0; k < 3; k++) {
            m5d_pixel(&s, 15.0 + 7.0 * k, 80, 45, after[k]);
            for (int ch = 0; ch < 4; ch++) moved = moved && fabsf(after[k][ch] - before[k][ch]) < 1e-5f;
        }
        CHECK(moved, "meta movida 10 quadros: as strips andam com ela");
        int n = seq_meta_separate(q, m);
        const SeqStrip* sa = m5d_find(q, "A");
        CHECK(n == 3 && q->strip_count == 3 && sa && fabs(sa->start - 11.0) < 1e-9, "Separar a meta: 3 strips de volta, A no quadro 11");
        bool back = true;
        for (int k = 0; k < 3; k++) {
            m5d_pixel(&s, 15.0 + 7.0 * k, 80, 45, after[k]);
            for (int ch = 0; ch < 4; ch++) back = back && fabsf(after[k][ch] - before[k][ch]) < 1e-5f;
        }
        CHECK(back, "separadas, mostram o mesmo de antes (10 quadros depois)");
    }
    scene_clear(&s);
}

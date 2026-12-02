// Collection tests (tlender_tests collections; included by test_core.c): the tree (names, nesting, moving, removing),
// the object links and the visibility they make (Exclude, the eye, Disable in Renders / Selection), the upkeep when
// objects go or are duplicated, collection instances (matrices, nesting, the render's triangles), merging an imported
// scene, .tlend v40 (and older files: everything in "Collection"), .blend there and back (the tree, the flags, the
// links, the instancing empties) and hair taking its instances from a collection.
#include "collection.h"
#include "fileio.h"
#include "io_common.h"

static int tc_cube(Scene* s, const char* name, vec3 at) {
    int i = scene_add_primitive(s, PRIM_CUBE, at);
    if (i >= 0) scene_rename_object(s, i, name);
    return i;
}

static void test_collections_tree(void) {
    printf("Coleções: árvore\n");
    Scene s;
    scene_init_default(&s);
    int coll = scene_coll_find(&s, "Collection");
    CHECK(s.colls.count == 2 && coll == 1 && s.colls.active == 1 && s.colls.items[1].parent == 0,
          "cena padrão: Scene Collection > Collection, ativa (%d coleções)", s.colls.count);
    CHECK(scene_coll_objects(&s, coll, false, NULL, 0) == 3, "os 3 objetos da cena padrão em Collection");
    int a = scene_coll_new(&s, coll, "Collection");
    int b = scene_coll_new(&s, coll, "Collection");
    CHECK(strcmp(scene_coll_name(&s, a), "Collection.001") == 0 && strcmp(scene_coll_name(&s, b), "Collection.002") == 0,
          "nomes únicos: %s %s", scene_coll_name(&s, a), scene_coll_name(&s, b));
    scene_coll_rename(&s, a, "Pedras");
    scene_coll_rename(&s, b, "Pedras");
    CHECK(strcmp(scene_coll_name(&s, b), "Pedras.001") == 0, "renomear para um nome em uso: %s", scene_coll_name(&s, b));
    int kids[8];
    CHECK(scene_coll_children(&s, coll, kids, 8) == 2 && kids[0] == a && kids[1] == b, "filhos na ordem de criação");
    // moving: b under a, then a under b refused (a cycle)
    CHECK(scene_coll_move(&s, b, a, -1), "mover Pedras.001 para dentro de Pedras");
    a = scene_coll_find(&s, "Pedras");
    b = scene_coll_find(&s, "Pedras.001");
    CHECK(s.colls.items[b].parent == a && scene_coll_depth(&s, b) == 3, "Pedras.001 dentro de Pedras (profundidade %d)",
          scene_coll_depth(&s, b));
    CHECK(!scene_coll_move(&s, a, b, -1), "ciclo recusado");
    // order: a new sibling of Collection put before it
    int c = scene_coll_new(&s, 0, "Luzes");
    CHECK(scene_coll_move(&s, c, 0, scene_coll_find(&s, "Collection")), "mover Luzes antes de Collection");
    int top[8], nt = scene_coll_children(&s, 0, top, 8);
    CHECK(nt == 2 && strcmp(scene_coll_name(&s, top[0]), "Luzes") == 0 && strcmp(scene_coll_name(&s, top[1]), "Collection") == 0,
          "ordem dos irmãos: %s, %s", nt > 0 ? scene_coll_name(&s, top[0]) : "-", nt > 1 ? scene_coll_name(&s, top[1]) : "-");
    // removing: its objects and children go to the parent
    a = scene_coll_find(&s, "Pedras");
    b = scene_coll_find(&s, "Pedras.001");
    int rock = tc_cube(&s, "Pedra", v3(3, 0, 0));
    scene_coll_move_object(&s, rock, b);
    scene_coll_remove(&s, a);
    b = scene_coll_find(&s, "Pedras.001");
    coll = scene_coll_find(&s, "Collection");
    CHECK(scene_coll_find(&s, "Pedras") < 0 && b > 0 && s.colls.items[b].parent == coll && scene_coll_has(&s, b, rock),
          "remover Pedras: o filho sobe para Collection, a pedra continua no filho");
    scene_coll_remove(&s, b);
    CHECK(scene_coll_has(&s, coll, rock) && scene_object_colls(&s, rock, NULL, 0) == 1, "remover Pedras.001: a pedra vai para Collection");
    scene_coll_remove(&s, 0);
    CHECK(s.colls.count >= 2 && strcmp(s.colls.items[0].name, "Scene Collection") == 0, "a Scene Collection não sai");
    // recursive objects (each once)
    int luz = scene_coll_find(&s, "Luzes");
    int sub = scene_coll_new(&s, luz, "Sub");
    scene_coll_link(&s, luz, rock);
    scene_coll_link(&s, sub, rock);
    CHECK(scene_coll_objects(&s, luz, true, NULL, 0) == 1 && scene_coll_objects(&s, luz, false, NULL, 0) == 1,
          "objetos recursivos sem repetir");
    scene_clear(&s);
}

static void test_collections_visibility(void) {
    printf("Coleções: ligações e visibilidade\n");
    Scene s;
    scene_init_default(&s);
    int coll = scene_coll_find(&s, "Collection");
    int x = scene_coll_new(&s, 0, "X");
    int cube = 0;
    scene_coll_link(&s, x, cube); // in Collection and X
    CHECK(scene_object_colls(&s, cube, NULL, 0) == 2, "o cubo em duas coleções");
    s.colls.items[coll].exclude = true;
    scene_colls_update(&s);
    CHECK(s.objects[cube].visible && !s.objects[1].visible, "excluir Collection: o cubo segue visível por X, a câmera some");
    s.colls.items[x].hide = true;
    scene_colls_update(&s);
    CHECK(!s.objects[cube].visible, "X oculta (olho): o cubo some");
    CHECK(!object_in_view_layer(&s, 1) && object_in_view_layer(&s, cube), "na camada: a câmera não, o cubo sim (X só oculta)");
    s.colls.items[coll].exclude = false;
    s.colls.items[x].hide = false;
    s.colls.items[x].hide_viewport = true; // the monitor
    scene_colls_update(&s);
    CHECK(s.objects[cube].visible, "um olho aberto basta (Collection mostra o cubo)");
    scene_coll_unlink(&s, coll, cube);
    scene_colls_update(&s);
    CHECK(!s.objects[cube].visible, "só em X (desligada nas viewports): oculto");
    s.colls.items[x].hide_viewport = false;
    s.colls.items[x].hide_render = true;
    s.colls.items[x].hide_select = true;
    scene_colls_update(&s);
    CHECK(s.objects[cube].visible && !object_renders(&s.objects[cube]) && s.objects[cube].coll_hide_select,
          "X desligada no render e na seleção: visível, fora do render, não selecionável");
    scene_deselect_all(&s);
    scene_select_all(&s);
    CHECK(!s.objects[cube].selected && s.objects[1].selected, "A não seleciona o cubo");
    // nested: a hidden parent hides the child's objects
    s.colls.items[x].hide_render = s.colls.items[x].hide_select = false;
    int y = scene_coll_new(&s, x, "Y");
    scene_coll_move_object(&s, cube, y);
    s.colls.items[x].exclude = true;
    scene_colls_update(&s);
    CHECK(!s.objects[cube].visible && (scene_coll_flags(&s, y) & COLLF_EXCLUDED), "pai excluído exclui o filho");
    s.colls.items[x].exclude = false;
    // the own eye
    object_set_hidden(&s, cube, true);
    CHECK(!s.objects[cube].visible && s.objects[cube].hide, "o olho do objeto");
    object_set_hidden(&s, cube, false);
    CHECK(s.objects[cube].visible, "o olho do objeto de volta");
    // an object in no collection belongs to the Scene Collection
    scene_coll_unlink(&s, y, cube);
    scene_colls_update(&s);
    CHECK(s.objects[cube].visible && scene_coll_objects(&s, 0, false, NULL, 0) == 1, "sem coleção: na Scene Collection");
    // the upkeep: deleting and duplicating objects
    scene_coll_move_object(&s, cube, y);
    scene_select_only(&s, 1); // the camera
    int freed[4];
    scene_delete_selected(&s, freed, 4);
    cube = 0;
    CHECK(scene_coll_has(&s, y, cube) && s.colls.link_count == 2, "excluir a câmera: as ligações seguem os índices (%d)",
          s.colls.link_count);
    scene_select_only(&s, cube);
    scene_duplicate_selected(&s);
    int copy = s.active;
    CHECK(copy != cube && scene_coll_has(&s, y, copy) && scene_object_colls(&s, copy, NULL, 0) == 1, "a cópia na mesma coleção");
    // new objects go to the active collection
    s.colls.active = x;
    int n = tc_cube(&s, "Novo", v3(0, 4, 0));
    CHECK(scene_coll_has(&s, x, n) && scene_object_colls(&s, n, NULL, 0) == 1, "objeto novo na coleção ativa");
    scene_clear(&s);
}

static float tc_mat_diff(mat4 a, mat4 b) {
    float d = 0.0f;
    for (int i = 0; i < 16; i++) d = fmaxf(d, fabsf(a.m[i] - b.m[i]));
    return d;
}

static void test_collections_instances(void) {
    printf("Coleções: instâncias\n");
    Scene s;
    scene_init_empty(&s);
    scene_colls_default(&s);
    int src = scene_coll_new(&s, 0, "Fonte");
    s.colls.active = src;
    int cube = tc_cube(&s, "Bloco", v3(1, 0, 0));
    s.objects[cube].rot = v3(0, 0, 0.5f);
    s.colls.items[src].instance_offset = v3(0.5f, 0, 0);
    s.colls.items[src].exclude = true; // Blender's usual setup: the source out of the view layer
    s.colls.active = 1;
    int e = scene_add_empty(&s, v3(0, 3, 0));
    s.objects[e].rot = v3(0.3f, 0, 0);
    s.objects[e].scale = v3(2, 2, 2);
    s.objects[e].instance_type = OBJ_INSTANCE_COLLECTION;
    s.objects[e].instance_collection = src;
    scene_evaluate(&s, -1);
    int n = 0;
    CollInstance* inst = scene_coll_instances(&s, false, &n);
    mat4 want = mat4_mul(mat4_mul(object_matrix(&s.objects[e]), mat4_translate(v3(-0.5f, 0, 0))), object_matrix(&s.objects[cube]));
    CHECK(n == 1 && inst[0].object == cube && inst[0].owner == e && tc_mat_diff(inst[0].m, want) < 1e-5f,
          "uma instância do bloco excluído, no empty menos o deslocamento (%d)", n);
    free(inst);
    CHECK(!s.objects[cube].visible, "o bloco em si não aparece (a coleção está excluída)");
    // nested: a second empty instancing a collection holding the first empty
    int outer = scene_coll_new(&s, 0, "Fora");
    scene_coll_move_object(&s, e, outer);
    s.colls.items[outer].exclude = true;
    int e2 = scene_add_empty(&s, v3(10, 0, 0));
    s.objects[e2].instance_type = OBJ_INSTANCE_COLLECTION;
    s.objects[e2].instance_collection = outer;
    scene_evaluate(&s, -1);
    inst = scene_coll_instances(&s, false, &n);
    mat4 want2 = mat4_mul(object_matrix(&s.objects[e2]), want);
    CHECK(n == 1 && tc_mat_diff(inst[0].m, want2) < 1e-4f, "instância aninhada (%d)", n);
    free(inst);
    // a cycle (a collection instancing itself through an empty in it) stops at the depth limit
    scene_coll_link(&s, outer, e2);
    inst = scene_coll_instances(&s, false, &n);
    CHECK(n > 0 && n <= TL_COLL_INSTANCE_DEPTH * 2, "ciclo de instâncias limitado (%d)", n);
    free(inst);
    scene_coll_unlink(&s, outer, e2);
    // the render: the instance's triangles are in the scene
    scene_add_camera(&s, v3(0, -10, 2), v3(TL_DEG2RAD(80), 0, 0));
    scene_evaluate(&s, -1);
    RenderScene rs;
    char err[256] = "";
    bool ok = render_scene_build(&s, &rs, err, sizeof err);
    CHECK(ok && rs.ntris == 12, "render: os 12 triângulos da instância (%u): %s", ok ? rs.ntris : 0, err);
    if (ok) render_scene_free(&rs);
    s.colls.items[src].hide_render = true; // the instanced object's own collection flags don't matter
    s.objects[e2].hide_render = true;      // the instancing empty's do
    scene_evaluate(&s, -1);
    ok = render_scene_build(&s, &rs, err, sizeof err);
    CHECK(ok && rs.ntris == 0, "render: empty fora do render, sem instância (%u)", ok ? rs.ntris : 0);
    if (ok) render_scene_free(&rs);
    // removing the collection clears the instancing
    scene_coll_remove(&s, scene_coll_find(&s, "Fonte"));
    CHECK(s.objects[e].instance_collection < 0 && s.objects[e].instance_type == OBJ_INSTANCE_NONE, "remover a coleção instanciada");
    scene_clear(&s);
}

static void test_collections_merge(void) {
    printf("Coleções: anexar uma cena importada\n");
    Scene dst, tmp;
    scene_init_default(&dst);
    int act = scene_coll_new(&dst, 0, "Importados");
    dst.colls.active = act;
    scene_init_empty(&tmp);
    scene_colls_ensure(&tmp);
    int t1 = scene_coll_new(&tmp, 0, "Arvores");
    int t2 = scene_coll_new(&tmp, t1, "Galhos");
    tmp.colls.items[t2].hide = true;
    tmp.colls.active = t2;
    int a = tc_cube(&tmp, "Galho", v3(0, 0, 0));
    tmp.colls.active = 0;
    int b = tc_cube(&tmp, "Solto", v3(1, 0, 0));
    int e = scene_add_empty(&tmp, v3(0, 0, 0));
    tmp.objects[e].instance_type = OBJ_INSTANCE_COLLECTION;
    tmp.objects[e].instance_collection = t1;
    (void)a, (void)b;
    int base = dst.object_count;
    CHECK(io_scene_merge(&dst, &tmp, NULL), "anexar");
    int ar = scene_coll_find(&dst, "Arvores"), ga = scene_coll_find(&dst, "Galhos");
    CHECK(ar > 0 && dst.colls.items[ar].parent == act && ga > 0 && dst.colls.items[ga].parent == ar && dst.colls.items[ga].hide,
          "a árvore importada dentro da coleção ativa, com os ajustes");
    CHECK(scene_coll_has(&dst, ga, base) && scene_object_colls(&dst, base, NULL, 0) == 1, "Galho só em Galhos");
    CHECK(scene_coll_has(&dst, act, base + 1), "o objeto da Scene Collection importada vai para a coleção ativa");
    CHECK(dst.objects[base + 2].instance_collection == ar, "o empty instancia a coleção anexada");
    scene_clear(&tmp);
    scene_clear(&dst);
}

// .tlend v40 and an older file
static void tc_strip_block(const char* path, const char* out_path) {
    FILE* f = tl_fopen(path, "rb");
    FILE* o = tl_fopen(out_path, "wb");
    if (!f || !o) {
        if (f) fclose(f);
        if (o) fclose(o);
        return;
    }
    char line[8192];
    bool first = true;
    static const char* const tags[] = { "collections ", "col ", "coln", "cl ", "oinst ", "hcoll ", "hcn", "pcolsys " };
    while (fgets(line, sizeof line, f)) {
        if (first) {
            fputs("TLENDER 38\n", o); // the version before collections
            first = false;
            continue;
        }
        bool skip = false;
        for (int k = 0; k < 8 && !skip; k++) skip = strncmp(line, tags[k], strlen(tags[k])) == 0;
        if (!skip) fputs(line, o);
    }
    fclose(f);
    fclose(o);
}

static void test_collections_file(void) {
    printf("Coleções: .tlend v40\n");
    Scene s;
    scene_init_default(&s);
    int x = scene_coll_new(&s, 1, "Pedras");
    Collection* cx = &s.colls.items[x];
    cx->color = 3;
    cx->exclude = true;
    cx->hide_render = true;
    cx->hide_select = true;
    cx->instance_offset = v3(0.25f, -1.0f, 2.0f);
    cx->expanded = false;
    int y = scene_coll_new(&s, 0, "Luzes");
    s.colls.items[y].hide = true;
    s.colls.items[y].hide_viewport = true;
    scene_coll_link(&s, x, 0);
    scene_coll_move_object(&s, 2, y);
    int e = scene_add_empty(&s, v3(0, 0, 3));
    s.objects[e].instance_type = OBJ_INSTANCE_COLLECTION;
    s.objects[e].instance_collection = x;
    s.objects[1].hide = true;
    s.colls.active = y;
    scene_colls_update(&s);
    char err[256] = "";
    View3D v;
    view3d_init(&v);
    CHECK(scene_save_file(&s, &v, "collections_test.tlend", err, sizeof err), "salvar: %s", err);
    Scene b;
    scene_init_empty(&b);
    CHECK(scene_load_file(&b, NULL, "collections_test.tlend", err, sizeof err), "abrir: %s", err);
    bool same = b.colls.count == s.colls.count && b.colls.link_count == s.colls.link_count && b.colls.active == s.colls.active;
    for (int i = 0; same && i < s.colls.count; i++) {
        const Collection *p = &s.colls.items[i], *q = &b.colls.items[i];
        same = strcmp(p->name, q->name) == 0 && p->parent == q->parent && p->color == q->color && p->exclude == q->exclude &&
               p->hide == q->hide && p->hide_viewport == q->hide_viewport && p->hide_render == q->hide_render &&
               p->hide_select == q->hide_select && p->expanded == q->expanded &&
               v3_len(v3_sub(p->instance_offset, q->instance_offset)) < 1e-6f;
    }
    for (int l = 0; same && l < s.colls.link_count; l++)
        same = s.colls.links[l].collection == b.colls.links[l].collection && s.colls.links[l].object == b.colls.links[l].object;
    CHECK(same, "árvore, ajustes, ligações e ativa iguais");
    CHECK(b.object_count == s.object_count && b.objects[e].instance_type == OBJ_INSTANCE_COLLECTION && b.objects[e].instance_collection == x,
          "o empty instancia Pedras");
    bool vis = true;
    for (int i = 0; i < s.object_count && i < b.object_count; i++)
        vis = vis && b.objects[i].visible == s.objects[i].visible && b.objects[i].hide == s.objects[i].hide &&
              object_renders(&b.objects[i]) == object_renders(&s.objects[i]);
    CHECK(vis, "visibilidade igual depois de abrir");
    // an older file: every object in "Collection"
    tc_strip_block("collections_test.tlend", "collections_old.tlend");
    Scene c;
    scene_init_empty(&c);
    CHECK(scene_load_file(&c, NULL, "collections_old.tlend", err, sizeof err), "abrir o v38: %s", err);
    int k = scene_coll_find(&c, "Collection");
    CHECK(c.colls.count == 2 && k == 1 && c.colls.active == 1 && scene_coll_objects(&c, k, false, NULL, 0) == c.object_count,
          "v38: tudo em Collection");
    CHECK(!c.objects[1].visible && c.objects[0].visible, "v38: o olho de cada objeto segue");
    scene_clear(&c);
    scene_clear(&b);
    scene_clear(&s);
    tl_remove_file("collections_test.tlend");
    tl_remove_file("collections_old.tlend");
}

// .blend there and back (each target): the tree, the flags, the links, the instancing empties
static void test_collections_blend(void) {
    printf("Coleções: .blend ida e volta\n");
    Scene s;
    scene_init_default(&s);
    int x = scene_coll_new(&s, 1, "Pedras");
    s.colls.items[x].color = 4;
    s.colls.items[x].exclude = true;
    s.colls.items[x].hide_render = true;
    s.colls.items[x].instance_offset = v3(0.5f, 0.0f, -1.0f);
    int y = scene_coll_new(&s, 0, "Luzes");
    s.colls.items[y].hide = true;
    s.colls.items[y].hide_select = true;
    int z = scene_coll_new(&s, y, "Sub");
    s.colls.items[z].hide_viewport = true;
    scene_coll_link(&s, x, 0);
    scene_coll_move_object(&s, 2, z);
    int e = scene_add_empty(&s, v3(0, 0, 3));
    s.objects[e].instance_type = OBJ_INSTANCE_COLLECTION;
    s.objects[e].instance_collection = x;
    scene_colls_update(&s);
    for (int t = 0; t < blend_export_target_count(); t++) {
        int version = blend_export_target(t)->version;
        char path[64];
        snprintf(path, sizeof path, "collections_test_%d.blend", version);
        BlendExportOptions eo;
        blend_export_options_default(&eo);
        eo.target_version = version;
        BlendExportReport rep;
        char err[256] = "";
        bool ok = blend_export_file(&s, path, &eo, &rep, err, sizeof err);
        CHECK(ok, "%d: exportar: %s", version, err);
        if (!ok) continue;
        Scene d;
        scene_init_empty(&d);
        BlendImportOptions io;
        blend_import_options_default(&io);
        io.append = false;
        BlendImport imp;
        ok = blend_import_file(&d, path, &io, &imp, err, sizeof err);
        CHECK(ok, "%d: importar: %s", version, err);
        if (!getenv("TLENDER_COLL_KEEP")) tl_remove_file(path);
        if (!ok) continue;
        blend_import_free(&imp);
        bool same = d.colls.count == s.colls.count;
        for (int i = 1; same && i < s.colls.count; i++) {
            const Collection* p = &s.colls.items[i];
            int k = scene_coll_find(&d, p->name);
            if (k < 0) {
                same = false;
                break;
            }
            const Collection* q = &d.colls.items[k];
            same = strcmp(scene_coll_name(&s, p->parent), scene_coll_name(&d, q->parent)) == 0 && p->color == q->color &&
                   p->exclude == q->exclude && p->hide == q->hide && p->hide_viewport == q->hide_viewport &&
                   p->hide_render == q->hide_render && p->hide_select == q->hide_select &&
                   v3_len(v3_sub(p->instance_offset, q->instance_offset)) < 1e-6f;
        }
        CHECK(same, "%d: coleções iguais (%d)", version, d.colls.count);
        if (!same && getenv("TLENDER_COLL_KEEP"))
            for (int i = 0; i < d.colls.count; i++)
                printf("    %s pai %d exc %d olho %d mon %d rnd %d sel %d cor %d off %g %g %g\n", d.colls.items[i].name, d.colls.items[i].parent,
                       d.colls.items[i].exclude, d.colls.items[i].hide, d.colls.items[i].hide_viewport, d.colls.items[i].hide_render,
                       d.colls.items[i].hide_select, d.colls.items[i].color, d.colls.items[i].instance_offset.x, d.colls.items[i].instance_offset.y, d.colls.items[i].instance_offset.z);
        int links = 0, wrong = 0;
        for (int i = 0; i < s.object_count; i++) {
            int j = -1;
            for (int k = 0; k < d.object_count; k++)
                if (strcmp(d.objects[k].name, s.objects[i].name) == 0) j = k;
            if (j < 0) {
                wrong++;
                continue;
            }
            int a[8], b[8], na = scene_object_colls(&s, i, a, 8), nb = scene_object_colls(&d, j, b, 8);
            if (na != nb) wrong++;
            for (int p = 0; p < na && p < 8; p++) {
                bool found = false;
                for (int q = 0; q < nb && q < 8; q++) found |= strcmp(scene_coll_name(&s, a[p]), scene_coll_name(&d, b[q])) == 0;
                if (!found) wrong++;
                links++;
            }
            if (d.objects[j].visible != s.objects[i].visible || object_renders(&d.objects[j]) != object_renders(&s.objects[i])) wrong++;
            if (s.objects[i].instance_type == OBJ_INSTANCE_COLLECTION &&
                (d.objects[j].instance_type != OBJ_INSTANCE_COLLECTION ||
                 strcmp(scene_coll_name(&d, d.objects[j].instance_collection), scene_coll_name(&s, s.objects[i].instance_collection)) != 0))
                wrong++;
        }
        CHECK(wrong == 0 && links >= 5, "%d: ligações, visibilidade e instância (%d erradas)", version, wrong);
        scene_clear(&d);
    }
    scene_clear(&s);
}

// Hair instancing a collection: its objects become the instanced ones; the weighted pick follows the weights
static void test_collections_hair(void) {
    printf("Coleções: hair espalhando uma coleção\n");
    Scene s;
    scene_init_empty(&s);
    scene_colls_default(&s);
    int ground = scene_add_primitive(&s, PRIM_PLANE, v3(0, 0, 0));
    s.objects[ground].scale = v3(10, 10, 1);
    int k = scene_coll_new(&s, 0, "Pedras");
    s.colls.active = k;
    tc_cube(&s, "PedraA", v3(0, 0, -5));
    tc_cube(&s, "PedraB", v3(1, 0, -5));
    tc_cube(&s, "PedraC", v3(2, 0, -5));
    s.colls.active = 1;
    scene_select_only(&s, ground);
    int ho = scene_add_hair(&s, ground, HAIR_PRESET_SCATTER);
    CHECK(ho >= 0, "hair de espalhar");
    if (ho < 0) {
        scene_clear(&s);
        return;
    }
    Hair* h = object_hair(&s, &s.objects[ho]);
    snprintf(h->inst_collection, sizeof h->inst_collection, "Pedras");
    h->count = 30000;
    h->min_dist = 0.0f;
    scene_colls_update(&s);
    CHECK(h->inst_count == 3 && strcmp(h->inst_objects[0], "PedraA") == 0 && strcmp(h->inst_objects[2], "PedraC") == 0,
          "os objetos da coleção viram as instâncias (%d)", h->inst_count);
    const Mesh* m = &s.meshes[s.objects[ground].mesh];
    HairChildren ch;
    memset(&ch, 0, sizeof ch);
    CHECK(hair_children_build(h, m, &ch), "tabela");
    uint32_t n0 = ch.obj_start[1] - ch.obj_start[0], n1 = ch.obj_start[2] - ch.obj_start[1], n2 = ch.obj_start[3] - ch.obj_start[2];
    CHECK(ch.count > 20000 && abs((int)n0 - (int)n1) < (int)ch.count / 20 && abs((int)n1 - (int)n2) < (int)ch.count / 20,
          "aleatório: proporções iguais (%u %u %u)", n0, n1, n2);
    hair_children_free(&ch);
    h->inst_pick = HAIR_PICK_WEIGHTED;
    h->inst_weight[0] = 1.0f, h->inst_weight[1] = 2.0f, h->inst_weight[2] = 0.0f;
    memset(&ch, 0, sizeof ch);
    hair_children_build(h, m, &ch);
    n0 = ch.obj_start[1] - ch.obj_start[0], n1 = ch.obj_start[2] - ch.obj_start[1], n2 = ch.obj_start[3] - ch.obj_start[2];
    double r = n0 ? (double)n1 / (double)n0 : 0.0;
    CHECK(n2 == 0 && r > 1.85 && r < 2.15, "por pesos 1:2:0 (%u %u %u)", n0, n1, n2);
    // the same table on every build (deterministic)
    HairChildren ch2;
    memset(&ch2, 0, sizeof ch2);
    hair_children_build(h, m, &ch2);
    CHECK(ch2.count == ch.count && memcmp(ch2.c, ch.c, sizeof *ch.c * ch.count) == 0, "determinístico");
    hair_children_free(&ch);
    hair_children_free(&ch2);
    // renaming the collection keeps the link; removing it leaves the objects as they were
    scene_coll_rename(&s, k, "Rochas");
    CHECK(strcmp(h->inst_collection, "Rochas") == 0, "renomear a coleção: o hair segue o nome");
    scene_coll_remove(&s, k);
    CHECK(h->inst_collection[0] == 0 && h->inst_count == 3, "remover a coleção: o hair fica com os objetos de antes");
    scene_clear(&s);
}

void test_collections_all(void) {
    test_collections_tree();
    test_collections_visibility();
    test_collections_instances();
    test_collections_merge();
    test_collections_file();
    test_collections_blend();
    test_collections_hair();
}

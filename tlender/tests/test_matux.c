// The materials experience (the materials wave of 2026-11-14): layers over the node tree (material_layers.h), the new
// presets, material parameters and instances (material_instance.h, the .tlend lines), textures dropped on the Shader
// Editor (nw_drop_images) and the manual's texts the tips show. tlender_tests matux. Included by test_core.c after
// test_shpreview.c (mat_new, nadd...).
#include "docs_nodes.h"
#include "material_instance.h"
#include "material_layers.h"
#include "material_presets.h"
#include "node_wrangler.h"
#include "svm_compile.h"

static int mx_principled_in(const char* name) { return nw_input(NODE_BSDF_PRINCIPLED, name); }

static bool mx_compiles(const NodeTree* t) {
    SvmCompiled c;
    svm_compile_material(t, &c, true);
    bool ok = c.ok && c.surface_entry >= 0;
    svm_compiled_free(&c);
    return ok;
}

static void test_matux_layers(void) {
    printf("matux: camadas sobre a árvore de nodes\n");
    static NodeTree t;
    nodetree_default_material(&t);
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(n == 1 && ls[0].mix == -1 && t.nodes[ls[0].shader].type == NODE_BSDF_PRINCIPLED, "material novo = uma camada base (%d)", n);
    int base_shader = ls[0].shader;
    int l1 = matlayer_add(&t, NODE_BSDF_PRINCIPLED);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(l1 == 1 && n == 2 && t.nodes[ls[1].mix].type == NODE_MIX_SHADER && ls[0].shader == base_shader, "uma camada por cima (%d, %d)", l1, n);
    CHECK(ls[1].mask == MATMASK_NONE && fabsf(ls[1].opacity - 1.0f) < 1e-6f, "sem máscara, opacidade 1");
    int o = nodetree_output_node(&t);
    CHECK(nodetree_input_link(&t, o, 0) >= 0 && t.links[nodetree_input_link(&t, o, 0)].from == ls[1].mix, "o Misturar shader vai na Superfície");
    t.nodes[ls[1].shader].in[0][0] = 0.9f; // the layer's color: red
    t.nodes[ls[1].shader].in[0][1] = 0.0f;
    matlayer_set_opacity(&t, 1, 0.4f);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(fabsf(ls[1].opacity - 0.4f) < 1e-6f && fabsf(t.nodes[ls[1].mix].in[0][0] - 0.4f) < 1e-6f, "opacidade = Fator do Misturar");
    // every mask kind: made, read back, its shape, the opacity kept; nothing left behind when it changes
    int nodes_before = t.node_count;
    for (int k = MATMASK_NOISE; k < MATMASK_CUSTOM; k++) {
        bool ok = matlayer_set_mask(&t, 1, k);
        n = matlayer_list(&t, ls, MATLAYER_MAX);
        CHECK(ok && ls[1].mask == k && ls[1].mask_ramp >= 0 && ls[1].mask_mul >= 0, "máscara %s lida de volta (%d)", matlayer_mask_name(k), ls[1].mask);
        CHECK(fabsf(ls[1].opacity - 0.4f) < 1e-6f, "máscara %s: a opacidade continua 0,4 (%.2f)", matlayer_mask_name(k), ls[1].opacity);
        CHECK(mx_compiles(&t), "máscara %s compila", matlayer_mask_name(k));
    }
    matlayer_set_mask_shape(&t, 1, 0.3f, 0.2f, true);
    float thr, soft;
    bool inv;
    CHECK(matlayer_mask_shape(&t, 1, &thr, &soft, &inv) && fabsf(thr - 0.3f) < 1e-5f && fabsf(soft - 0.2f) < 1e-5f && inv,
          "forma da máscara: limiar, suavidade e inverter (%.2f %.2f %d)", thr, soft, inv);
    matlayer_set_mask(&t, 1, MATMASK_NONE);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(ls[1].mask == MATMASK_NONE && t.node_count == nodes_before, "sem máscara: os nodes das máscaras saíram (%d, antes %d)", t.node_count, nodes_before);
    CHECK(fabsf(t.nodes[ls[1].mix].in[0][0] - 0.4f) < 1e-6f, "sem máscara: o Fator volta a ser a opacidade");
    // a second layer, moved down and up
    int l2 = matlayer_add(&t, NODE_EMISSION);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(l2 == 2 && n == 3 && t.nodes[ls[2].shader].type == NODE_EMISSION, "segunda camada (Emissão) no topo");
    snprintf(t.nodes[ls[2].mix].label, sizeof t.nodes[0].label, "%s", "Brilho");
    matlayer_set_mask(&t, 2, MATMASK_FACING);
    CHECK(matlayer_move(&t, 2, -1), "descer a camada de cima");
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    bool msgid;
    CHECK(n == 3 && t.nodes[ls[1].shader].type == NODE_EMISSION && ls[1].mask == MATMASK_FACING && !strcmp(matlayer_name(&t, &ls[1], &msgid), "Brilho"),
          "a Emissão desceu com a máscara e o nome");
    CHECK(t.nodes[ls[2].shader].type == NODE_BSDF_PRINCIPLED && fabsf(ls[2].opacity - 0.4f) < 1e-6f, "a vermelha subiu com a opacidade");
    CHECK(matlayer_move(&t, 1, -1), "trocar com a base");
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(t.nodes[ls[0].shader].type == NODE_EMISSION && ls[1].mask == MATMASK_FACING, "a base e a primeira camada trocam de shader; a máscara fica");
    CHECK(!matlayer_move(&t, 2, 1) && !matlayer_move(&t, 0, -1), "não passa das pontas");
    CHECK(mx_compiles(&t), "três camadas compilam");
    // removing: the middle layer, then the base (the first layer becomes the base)
    int before = t.node_count;
    CHECK(matlayer_remove(&t, 1), "remover a camada do meio");
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(n == 2 && t.node_count < before, "duas camadas, nodes removidos (%d < %d)", t.node_count, before);
    CHECK(matlayer_remove(&t, 0), "remover a base");
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(n == 1 && ls[0].mix == -1 && t.nodes[ls[0].shader].type == NODE_BSDF_PRINCIPLED && t.nodes[ls[0].shader].in[0][1] == 0.0f,
          "a vermelha virou a base");
    int mixes = 0;
    for (int i = 0; i < t.node_count; i++) mixes += t.nodes[i].type == NODE_MIX_SHADER;
    CHECK(mixes == 0 && !matlayer_remove(&t, 0), "nenhum Misturar sobrando; a última camada fica (%d)", mixes);
    // a custom mask is kept as the user's nodes
    matlayer_add(&t, NODE_BSDF_DIFFUSE);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    int wire = nodetree_add_node(&t, NODE_WIREFRAME, -600, 400);
    nodetree_link(&t, wire, 0, ls[1].mix, 0);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(ls[1].mask == MATMASK_CUSTOM, "Aramado no Fator = máscara personalizada");
    matlayer_set_opacity(&t, 1, 0.5f);
    n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(ls[1].mask_mul >= 0 && fabsf(ls[1].opacity - 0.5f) < 1e-6f, "opacidade numa máscara personalizada: um Multiplicar entra");
    matlayer_set_mask(&t, 1, MATMASK_NOISE);
    bool wire_left = false;
    for (int i = 0; i < t.node_count; i++) wire_left |= t.nodes[i].type == NODE_WIREFRAME;
    CHECK(wire_left, "trocar a máscara personalizada não apaga os nodes do usuário");
}

static void test_matux_layer_tree(void) {
    printf("matux: camada vinda de uma predefinição\n");
    static NodeTree t, src;
    nodetree_default_material(&t);
    material_preset_build(&src, MATPRESET_MARBLE);
    int before = t.node_count;
    int l = matlayer_add_tree(&t, &src);
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(l == 1 && n == 2, "o mármore entrou como camada (%d, %d)", l, n);
    CHECK(t.node_count == before + (src.node_count - 1) + 1, "copiou os nodes do mármore menos a saída, mais o Misturar (%d)", t.node_count);
    int base_in = mx_principled_in("Base Color");
    int lk = nodetree_input_link(&t, ls[1].shader, base_in);
    CHECK(lk >= 0 && t.nodes[t.links[lk].from].type == NODE_COLOR_RAMP, "as ligações da cópia vieram junto (rampa na Cor base)");
    CHECK(mx_compiles(&t), "compila");
}

static void test_matux_presets(void) {
    printf("matux: predefinições novas e grupos\n");
    int counts[MATPRESET_CATEGORIES] = { 0 };
    for (int p = 0; p < MATPRESET_COUNT; p++) {
        int c = material_preset_category(p);
        CHECK(c >= 0 && c < MATPRESET_CATEGORIES, "%s: grupo válido", material_preset_name(p));
        counts[c]++;
        CHECK(material_preset_name(p)[0] && material_preset_tip(p)[0], "%d: nome e dica", p);
    }
    for (int c = 0; c < MATPRESET_CATEGORIES; c++) CHECK(counts[c] > 0, "grupo %s tem materiais", material_preset_category_name(c));
    bool seen[MATPRESET_CATEGORIES] = { 0 };
    for (int pos = 0; pos < MATPRESET_CATEGORIES; pos++) seen[material_preset_category_at(pos)] = true;
    int all = 0;
    for (int c = 0; c < MATPRESET_CATEGORIES; c++) all += seen[c];
    CHECK(all == MATPRESET_CATEGORIES && material_preset_category_at(0) == material_preset_category(MATPRESET_PLASTIC),
          "a ordem dos grupos tem todos, os Básicos primeiro");
    static NodeTree t;
    material_preset_build(&t, MATPRESET_RUSTY_IRON);
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(&t, ls, MATLAYER_MAX);
    CHECK(n == 2 && ls[1].mask == MATMASK_NOISE && !strcmp(t.nodes[ls[1].mix].label, "Ferrugem"), "Ferro enferrujado: duas camadas, ferrugem por ruído");
    material_preset_build(&t, MATPRESET_SKIN_LIGHT);
    int p = nodetree_surface_principled(&t);
    CHECK(p >= 0 && t.nodes[p].in[mx_principled_in("Subsurface Weight")][0] == 1.0f, "Pele clara: subsuperfície");
    material_preset_build(&t, MATPRESET_GLASS);
    p = nodetree_surface_principled(&t);
    CHECK(p >= 0 && t.nodes[p].in[mx_principled_in("Transmission Weight")][0] == 1.0f, "Vidro: transmissão");
    material_preset_build(&t, MATPRESET_GOLD);
    p = nodetree_surface_principled(&t);
    CHECK(p >= 0 && t.nodes[p].in[mx_principled_in("Metallic")][0] == 1.0f, "Ouro: metálico");
}

static void test_matux_params(void) {
    printf("matux: parâmetros e instâncias\n");
    static Scene s;
    scene_init_empty(&s);
    int base = scene_add_material(&s, "Base");
    NodeTree* t = s.materials[base].tree;
    int p = nodetree_surface_principled(t);
    int ci = mx_principled_in("Base Color"), ri = mx_principled_in("Roughness");
    t->nodes[p].in[ci][0] = 0.2f, t->nodes[p].in[ci][1] = 0.4f, t->nodes[p].in[ci][2] = 0.6f;
    int pc = matparam_expose(t, p, ci), pr = matparam_expose(t, p, ri);
    CHECK(pc >= 0 && pr >= 0 && matparam_is(&t->nodes[pc]) && t->nodes[pc].type == NODE_RGB && t->nodes[pr].type == NODE_VALUE,
          "expor a Cor base (RGB) e a Rugosidade (Valor)");
    CHECK(fabsf(t->nodes[pc].value[1] - 0.4f) < 1e-6f && fabsf(t->nodes[pr].value[0] - 0.5f) < 1e-6f, "os parâmetros guardam o valor da entrada");
    CHECK(nodetree_input_link(t, p, ci) >= 0 && matparam_expose(t, p, ci) < 0, "a entrada fica ligada; não expõe duas vezes");
    CHECK(matparam_expose(t, p, mx_principled_in("Normal")) < 0, "uma entrada vetorial sem valor não vira parâmetro");
    char cname[NODE_LABEL_LEN];
    snprintf(cname, sizeof cname, "%s", t->nodes[pc].label);
    int ps[MATPARAM_MAX];
    CHECK(matparam_list(t, ps, MATPARAM_MAX) == 2 && matparam_find(t, cname) == pc, "a lista e a busca pelo nome (%s)", cname);
    int inst = scene_add_material_instance(&s, base);
    CHECK(inst >= 0 && material_parent(&s, inst) == base && strstr(s.materials[inst].name, "Inst"), "instância criada (%s)", inst >= 0 ? s.materials[inst].name : "?");
    scene_sync_material_instances(&s);
    NodeTree* it = s.materials[inst].tree;
    // the instance changes its color: becomes an override; the parent's changes come through, the color stays
    int q = matparam_find(it, cname);
    float red[4] = { 1, 0, 0, 1 };
    matparam_put(it, q, red);
    scene_sync_material_instances(&s);
    CHECK(material_overrides(&s.materials[inst], cname), "editar o valor na instância marca a sobrescrita");
    t = s.materials[base].tree;
    int extra = nodetree_add_node(t, NODE_BSDF_DIFFUSE, -300, 300); // a structural edit of the parent
    (void)extra;
    float rough9[4] = { 0.9f, 0, 0, 0 };
    matparam_put(t, matparam_find(t, t->nodes[pr].label), rough9);
    int r = scene_sync_material_instances(&s);
    it = s.materials[inst].tree;
    CHECK(r == 1 && it->node_count == t->node_count, "a mudança do material base chega à instância (%d nodes)", it->node_count);
    float v[4];
    matparam_get(it, matparam_find(it, cname), v);
    CHECK(v[0] == 1.0f && v[1] == 0.0f, "a cor sobrescrita continua a da instância");
    matparam_get(it, matparam_find(it, t->nodes[pr].label), v);
    CHECK(fabsf(v[0] - 0.9f) < 1e-6f, "a rugosidade (não sobrescrita) segue o base");
    CHECK(scene_sync_material_instances(&s) == 0, "sem mudança: nada refeito");
    // a node edit inside the instance other than a parameter goes back
    it->nodes[0].in[0][0] = 0.123f;
    it->nodes[0].x += 50.0f; // positions don't count
    scene_sync_material_instances(&s);
    CHECK(s.materials[inst].tree->nodes[0].in[0][0] != 0.123f || t->nodes[0].in[0][0] == 0.123f, "edição fora dos parâmetros volta ao do base");
    // not overriding takes the parent's value back
    material_set_override(&s, inst, cname, false);
    matparam_get(s.materials[inst].tree, matparam_find(s.materials[inst].tree, cname), v);
    CHECK(!material_overrides(&s.materials[inst], cname) && fabsf(v[1] - 0.4f) < 1e-6f, "desmarcar volta ao valor do base");
    material_set_override(&s, inst, cname, true);
    matparam_put(s.materials[inst].tree, matparam_find(s.materials[inst].tree, cname), red);
    scene_sync_material_instances(&s);
    // an instance of an instance follows the root
    int inst2 = scene_add_material_instance(&s, inst);
    CHECK(inst2 >= 0 && material_parent(&s, inst2) == base, "instância de uma instância segue o base");
    // the .tlend: parameters, instance and overrides
    char path[512];
    snprintf(path, sizeof path, "%s", "matux_instances.tlend");
    char err[256] = "";
    static View3D view;
    view3d_init(&view);
    bool saved = scene_save_file(&s, &view, path, err, sizeof err);
    CHECK(saved, "gravar (%s)", err);
    static Scene l;
    bool loaded = saved && scene_load_file(&l, &view, path, err, sizeof err);
    CHECK(loaded, "abrir (%s)", err);
    if (loaded) {
        CHECK(l.material_count == s.material_count && material_parent(&l, inst) == base && material_overrides(&l.materials[inst], cname),
              "a instância e a sobrescrita voltam do arquivo");
        CHECK(matparam_list(l.materials[base].tree, ps, MATPARAM_MAX) == 2, "os parâmetros voltam do arquivo (a marca no Valor/RGB)");
        scene_sync_material_instances(&l);
        matparam_get(l.materials[inst].tree, matparam_find(l.materials[inst].tree, cname), v);
        CHECK(v[0] == 1.0f && v[1] == 0.0f, "depois de abrir, a instância mantém a sua cor");
        scene_clear(&l);
    }
    remove(path);
    // copies into another scene stop being instances; bad parents are dropped
    Material c;
    material_copy(&c, &s.materials[inst]);
    material_detach_instance(&c);
    CHECK(c.instance_of == 0 && c.override_count == 0 && c.tree, "a cópia solta é um material comum");
    material_free(&c);
    s.materials[inst2].instance_of = 999;
    scene_sync_material_instances(&s);
    CHECK(s.materials[inst2].instance_of == 0, "pai inválido: vira material comum");
    CHECK(mx_compiles(s.materials[inst].tree), "a instância compila");
    scene_clear(&s);
}

static void test_matux_drop(void) {
    printf("matux: texturas soltas no Editor de shader\n");
    static NodeTree t;
    nodetree_default_material(&t);
    const char* files[] = { "C:/tex/wood_albedo.png", "C:/tex/wood_roughness.jpg", "C:/tex/wood_normal.png", "C:/tex/readme.txt" };
    CHECK(nw_is_image_file(files[0]) && nw_is_image_file("A.EXR") && !nw_is_image_file(files[3]) && !nw_is_image_file("noext"), "extensões de imagem");
    int used = nw_drop_images(&t, files, 4, 0, 0);
    int p = nodetree_surface_principled(&t);
    CHECK(used == 3, "três imagens usadas (%d)", used);
    int lc = nodetree_input_link(&t, p, mx_principled_in("Base Color")), ln = nodetree_input_link(&t, p, mx_principled_in("Normal"));
    CHECK(lc >= 0 && t.nodes[t.links[lc].from].type == NODE_TEX_IMAGE, "albedo na Cor base");
    CHECK(ln >= 0 && t.nodes[t.links[ln].from].type == NODE_NORMAL_MAP, "normal pelo Mapa normal");
    static NodeTree u;
    nodetree_default_material(&u);
    const char* one[] = { "C:/fotos/parede.jpg" };
    used = nw_drop_images(&u, one, 1, 100, 200);
    p = nodetree_surface_principled(&u);
    lc = nodetree_input_link(&u, p, mx_principled_in("Base Color"));
    CHECK(used == 1 && lc >= 0 && !strcmp(u.nodes[u.links[lc].from].image, one[0]), "uma imagem sem nome conhecido vai na Cor base");
    const char* none[] = { "a.txt" };
    CHECK(nw_drop_images(&u, none, 1, 0, 0) == 0, "nada de imagem: nada muda");
}

static void test_matux_tips(void) {
    printf("matux: textos do manual para as dicas\n");
    int langs[2] = { LANG_PT_BR, LANG_EN };
    for (int k = 0; k < 2; k++) {
        const DocNodes* d = docs_nodes_get(langs[k]);
        DocNodeView v;
        bool ok = docs_node_view("ShaderNodeBsdfPrincipled", &v);
        int e = docs_nodes_find(d, "ShaderNodeBsdfPrincipled");
        int ci = mx_principled_in("Base Color"), ri = mx_principled_in("Roughness");
        const char* a = ok && e >= 0 ? docs_node_socket_text(d, e, &v, DNL_IN, ci) : NULL;
        const char* b = ok && e >= 0 ? docs_node_socket_text(d, e, &v, DNL_IN, ri) : NULL;
        const char* sum = e >= 0 ? docs_node_summary(d, e) : NULL;
        CHECK(a && a[0] && b && b[0] && sum && sum[0], "Principled: resumo, Cor base e Rugosidade têm texto (idioma %d)", langs[k]);
    }
    i18n_set_language(LANG_PT_BR);
}

static void test_matux_all(void) {
    test_matux_layers();
    test_matux_layer_tree();
    test_matux_presets();
    test_matux_params();
    test_matux_drop();
    test_matux_tips();
}

static int test_matux_main(void) {
    test_matux_all();
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

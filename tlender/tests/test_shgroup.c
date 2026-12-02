// Shader node groups (shgroup.h; tlender_tests shgroup): the group as data of the scene, its node types, the interface
// edits remapping every tree that uses it, cycles, the uid through an undo snapshot. Included by test_core.c.
#include "matpreview.h"
#include "shgroup.h"
#include "viewport_hash.h"
#include "blend_export.h"
#include "blend_import.h"
#include "clipboard.h"
#include "extdata.h"
#include "imagelib.h"
#include "io_common.h"
#include "sky.h"
#include "tlend_engine.h"

static ShGroupSocket sg_sock(const char* name, int type, float v) {
    ShGroupSocket k;
    shgroup_socket_init(&k, name, type);
    k.def[0] = v;
    if (type != SOCK_FLOAT) k.def[1] = k.def[2] = v, k.def[3] = 1.0f;
    return k;
}

static int sg_find(const NodeTree* t, int type) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

// Is input (to, to_sock) fed by (from, from_sock)?
static bool sg_linked(const NodeTree* t, int from, int from_sock, int to, int to_sock) {
    int l = nodetree_input_link(t, to, to_sock);
    return l >= 0 && t->links[l].from == from && t->links[l].from_sock == from_sock;
}

static void test_shgroup_data(void) {
    printf("Grupos de nós: dados, interface, ciclos e uid\n");
    Scene s;
    scene_init_empty(&s);
    int gi = shgroup_new(&s, "NG_a");
    CHECK(gi == 0 && shgroup_count(&s) == 1, "criar: índice %d", gi);
    ShGroup* g = shgroup_at(&s, 0);
    if (!g) return; // without the module nothing below can run
    int again = shgroup_new(&s, "NG_a");
    CHECK(again == 1 && strcmp(shgroup_at(&s, 1)->name, "NG_a.001") == 0, "nome repetido vira NG_a.001");
    shgroup_rename(&s, 1, "NG_a");
    CHECK(strcmp(shgroup_at(&s, 1)->name, "NG_a.001") == 0, "renomear para um nome em uso mantém o nome único");
    shgroup_rename(&s, 1, "NG_b");
    CHECK(shgroup_find(&s, "NG_b") == 1, "renomear");
    int ty = shgroup_node_type(g, SHG_ROLE_INSTANCE);
    CHECK(node_type_is_shgroup(ty) && shgroup_of_type(ty) == g && shgroup_type_role(ty) == SHG_ROLE_INSTANCE &&
              shgroup_of_tree(&s, g->tree) == 0,
          "o tipo da instância leva ao grupo");
    CHECK(g->tree->node_count == 2 && sg_find(g->tree, shgroup_node_type(g, SHG_ROLE_INPUT)) == 0 &&
              sg_find(g->tree, shgroup_node_type(g, SHG_ROLE_OUTPUT)) == 1,
          "grupo novo: Group Input e Group Output");

    // interface: color and factor in, shader and float out
    ShGroupSocket col = sg_sock("Cor", SOCK_COLOR, 0.25f), fac = sg_sock("Fator", SOCK_FLOAT, 0.5f);
    ShGroupSocket sh = sg_sock("Shader", SOCK_SHADER, 0), val = sg_sock("Valor", SOCK_FLOAT, 0.125f);
    CHECK(shgroup_iface_add(&s, g, false, &col) == 0 && shgroup_iface_add(&s, g, false, &fac) == 1 &&
              shgroup_iface_add(&s, g, true, &sh) == 0 && shgroup_iface_add(&s, g, true, &val) == 1,
          "adicionar sockets");
    const NodeDef* d = node_def(ty);
    CHECK(d && d->nin == 2 && d->nout == 2 && strcmp(d->in[0].name, "Cor") == 0 && d->out[0].type == SOCK_SHADER &&
              strcmp(d->label, "NG_a") == 0 && strcmp(d->idname, "ShaderNodeGroup") == 0,
          "NodeDef da instância pela interface");
    CHECK(d && g->in[0].ident[0] && strcmp(g->in[0].ident, g->in[1].ident) != 0, "identificadores próprios");
    const NodeDef* di = node_def(shgroup_node_type(g, SHG_ROLE_INPUT));
    const NodeDef* dout = node_def(shgroup_node_type(g, SHG_ROLE_OUTPUT));
    CHECK(di && di->nin == 0 && di->nout == 2 && dout && dout->nin == 2 && dout->nout == 0, "NodeDefs de entrada e saída");
    ShGroupSocket bad = sg_sock("", SOCK_FLOAT, 0);
    CHECK(shgroup_iface_add(&s, g, false, &bad) == -1, "socket sem nome recusado");

    // inside: Group Input -> (Fator) -> Group Output "Valor", Cor -> Emission -> "Shader"
    NodeTree* gt = g->tree;
    int in = 0, out = 1, em = nodetree_add_node(gt, NODE_EMISSION, 0, 0);
    CHECK(nodetree_link(gt, in, 0, em, 0) && nodetree_link(gt, em, 0, out, 0) && nodetree_link(gt, in, 1, out, 1),
          "ligar dentro do grupo");

    // two materials using it
    int m[2], inst[2], rgb[2], mx[2], mout[2];
    for (int k = 0; k < 2; k++) {
        m[k] = scene_add_material(&s, k ? "M2" : "M1");
        NodeTree* t = s.materials[m[k]].tree;
        nodetree_init(t);
        mout[k] = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 600, 0);
        rgb[k] = nodetree_add_node(t, NODE_RGB, 0, 0);
        inst[k] = shgroup_add_instance(&s, t, g, 200, 0);
        mx[k] = nodetree_add_node(t, NODE_MATH, 400, 0);
        CHECK(inst[k] >= 0 && t->nodes[inst[k]].in[0][0] == 0.25f && t->nodes[inst[k]].in[1][0] == 0.5f,
              "instância nasce com os padrões da interface");
        if (inst[k] < 0) return;
        CHECK(nodetree_link(t, rgb[k], 0, inst[k], 0) && nodetree_link(t, inst[k], 0, mout[k], 0) &&
                  nodetree_link(t, inst[k], 1, mx[k], 0),
              "ligar a instância");
        t->nodes[inst[k]].in[1][0] = 0.75f + 0.01f * (float)k;
        CHECK(node_input_available(&t->nodes[inst[k]], 1) && node_output_available(&t->nodes[inst[k]], 1),
              "sockets do grupo disponíveis");
    }
    CHECK(shgroup_users(&s, 0) == 2, "2 materiais usam o grupo (%d)", shgroup_users(&s, 0));

    // move input 1 (Fator) before Cor: values and links follow, in the materials and inside the group
    CHECK(shgroup_iface_move(&s, g, false, 1, 0), "mover entrada");
    for (int k = 0; k < 2; k++) {
        NodeTree* t = s.materials[m[k]].tree;
        CHECK(sg_linked(t, rgb[k], 0, inst[k], 1) && t->nodes[inst[k]].in[0][0] == 0.75f + 0.01f * (float)k &&
                  t->nodes[inst[k]].in[1][0] == 0.25f,
              "material %d: ligação e valor seguem a entrada movida", k + 1);
    }
    CHECK(sg_linked(gt, in, 1, em, 0) && sg_linked(gt, in, 0, out, 1), "dentro do grupo: as saídas do Group Input seguem");

    // add then remove an input: the others keep values and links
    ShGroupSocket extra = sg_sock("Extra", SOCK_VECTOR, 2.0f);
    CHECK(shgroup_iface_add(&s, g, false, &extra) == 2 && s.materials[m[1]].tree->nodes[inst[1]].in[2][1] == 2.0f,
          "entrada nova com o padrão nas instâncias");
    CHECK(shgroup_iface_remove(&s, g, false, 0), "remover a entrada Fator");
    for (int k = 0; k < 2; k++) {
        NodeTree* t = s.materials[m[k]].tree;
        CHECK(sg_linked(t, rgb[k], 0, inst[k], 0) && t->nodes[inst[k]].in[0][0] == 0.25f &&
                  t->nodes[inst[k]].in[1][1] == 2.0f && node_def(ty)->nin == 2,
              "material %d: remapeado depois de remover", k + 1);
    }
    CHECK(sg_linked(gt, in, 0, em, 0) && nodetree_input_link(gt, out, 1) < 0,
          "a ligação da entrada removida some, a outra segue");

    // remove output 0 (Shader): the links from the instance's output 0 go, those from output 1 move down
    CHECK(shgroup_iface_remove(&s, g, true, 0), "remover a saída Shader");
    for (int k = 0; k < 2; k++) {
        NodeTree* t = s.materials[m[k]].tree;
        CHECK(nodetree_input_link(t, mout[k], 0) < 0 && sg_linked(t, inst[k], 0, mx[k], 0),
              "material %d: saídas remapeadas", k + 1);
    }
    CHECK(nodetree_input_link(gt, out, 0) < 0, "dentro: a ligação da saída removida some");

    // a type change to shader drops the socket's links; float -> color keeps them and resets the value
    nodetree_link(gt, in, 0, out, 0);
    ShGroupSocket as_color = sg_sock("Valor", SOCK_COLOR, 0.5f);
    CHECK(shgroup_iface_set(&s, g, true, 0, &as_color) && sg_linked(s.materials[m[0]].tree, inst[0], 0, mx[0], 0) &&
              sg_linked(gt, in, 0, out, 0) && gt->nodes[out].in[0][1] == 0.5f,
          "float -> cor mantém as ligações e põe o padrão");
    ShGroupSocket as_shader = sg_sock("Valor", SOCK_SHADER, 0);
    CHECK(shgroup_iface_set(&s, g, true, 0, &as_shader) && nodetree_input_link(s.materials[m[0]].tree, mx[0], 0) < 0 &&
              nodetree_input_link(gt, out, 0) < 0,
          "virar shader solta as ligações");

    // cycles: A holds B, so B can't hold A, nor a group itself
    ShGroup* a = shgroup_at(&s, 0);
    ShGroup* b = shgroup_at(&s, 1);
    CHECK(shgroup_add_instance(&s, a->tree, a, 0, 0) == -1, "grupo dentro dele mesmo recusado");
    CHECK(shgroup_add_instance(&s, a->tree, b, 0, 0) >= 0, "A usa B");
    CHECK(shgroup_would_cycle(b, a) && shgroup_add_instance(&s, b->tree, a, 0, 0) == -1, "ciclo A->B->A recusado");
    int ci = shgroup_new(&s, "NG_c");
    ShGroup* c = shgroup_at(&s, ci);
    CHECK(shgroup_add_instance(&s, b->tree, c, 0, 0) >= 0 && shgroup_add_instance(&s, c->tree, a, 0, 0) == -1,
          "ciclo A->B->C->A recusado");
    CHECK(!shgroup_would_cycle(NULL, a) && shgroup_would_cycle(c, shgroup_at(&s, ci)), "material nunca faz ciclo");
    const ShGroup* used[8];
    int nu = shgroup_used(s.materials[m[0]].tree, used, 8);
    CHECK(nu == 3 && used[0] == a, "grupos usados, aninhados, cada um uma vez (%d)", nu);

    // duplicate: its own uid, its inner Group Input / Output its own
    int di2 = shgroup_duplicate(&s, 0);
    ShGroup* dup = shgroup_at(&s, di2);
    CHECK(dup && dup->uid != a->uid && strcmp(dup->name, "NG_a.001") == 0 && dup->nin == a->nin && dup->tree != a->tree &&
              sg_find(dup->tree, shgroup_node_type(dup, SHG_ROLE_INPUT)) >= 0 &&
              sg_find(dup->tree, shgroup_node_type(a, SHG_ROLE_INPUT)) < 0 &&
              sg_find(dup->tree, shgroup_node_type(b, SHG_ROLE_INSTANCE)) >= 0,
          "duplicar: uid próprio, B compartilhado");

    // an undo snapshot brings the same uid back with the old interface and tree
    bool ok = false;
    void* snap = shgroups_pack(&s, &ok);
    CHECK(ok && snap && shgroups_pack_bytes(snap) > 0, "foto para o desfazer");
    uint32_t uid = a->uid;
    int nin_before = a->nin;
    shgroup_iface_remove(&s, a, false, 0);
    shgroup_rename(&s, 0, "NG_mudado");
    CHECK(shgroups_unpack(&s, snap), "restaurar");
    a = shgroup_at(&s, 0);
    CHECK(a && a->uid == uid && a->nin == nin_before && strcmp(a->name, "NG_a") == 0 && shgroup_of_type(ty) == a &&
              node_def(ty) && node_def(ty)->nin == nin_before,
          "o uid e o tipo continuam valendo depois de desfazer");
    shgroups_pack_free(snap);

    // remove: refused while used, forced takes the instances
    CHECK(!shgroup_remove(&s, 0, false) && shgroup_count(&s) == 4, "apagar grupo usado: recusado");
    CHECK(shgroup_remove(&s, 0, true) && shgroup_count(&s) == 3, "apagar à força");
    CHECK(sg_find(s.materials[m[0]].tree, ty) < 0 && sg_find(s.materials[m[1]].tree, ty) < 0 && !node_def(ty),
          "as instâncias somem e o tipo morre");
    int bty = shgroup_node_type(shgroup_at(&s, 0), SHG_ROLE_INSTANCE);
    scene_clear(&s);
    CHECK(!s.sh_groups && !node_def(bty), "limpar a cena libera os grupos");
}

// --- G2: the compiler flattens the groups ---------------------------------------------------------------------------

// kmat, program, constants and what the compiler says about them: the same
static bool sg_same(const SvmCompiled* a, const SvmCompiled* b) {
    return a->ok && b->ok && memcmp(a->kmat, b->kmat, sizeof a->kmat) == 0 && a->code_len == b->code_len &&
           a->pool_len == b->pool_len && a->reloc_len == b->reloc_len && a->surface_entry == b->surface_entry &&
           a->volume_entry == b->volume_entry && a->node_groups == b->node_groups &&
           (!a->code_len || memcmp(a->code, b->code, sizeof *a->code * (size_t)a->code_len) == 0) &&
           (!a->pool_len || memcmp(a->pool, b->pool, sizeof *a->pool * (size_t)a->pool_len) == 0);
}

static void sg_same_program(const NodeTree* grouped, const NodeTree* flat, const char* what) {
    SvmCompiled a, b;
    svm_compile_material(grouped, &a, false);
    svm_compile_material(flat, &b, false);
    CHECK(sg_same(&a, &b), "%s: kmat e programa iguais (ok %d/%d, %d/%d palavras, \"%s\")", what, a.ok, b.ok, a.code_len,
          b.code_len, a.error);
    svm_compiled_free(&a);
    svm_compiled_free(&b);
}

static void sg_world_same(const NodeTree* grouped, const NodeTree* flat, const char* what) {
    SvmCompiled a, b;
    svm_compile_world(grouped, &a, NULL, NULL);
    svm_compile_world(flat, &b, NULL, NULL);
    CHECK(sg_same(&a, &b), "%s: World compila igual (\"%s\")", what, a.error);
    svm_compiled_free(&a);
    svm_compiled_free(&b);
}

// The color (or value, as gray) of a node output at a point
static void sg_value(const NodeTree* t, int node, int sock, float rgb[3]) {
    RenderShaderEval* e = render_shader_eval_new(t, RSE_PREVIEW, node, sock, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    rgb[0] = rgb[1] = rgb[2] = -1.0f;
    if (e) render_shader_eval_value(e, v3(0.31f, 0.27f, 0.11f), v3(0, 0, 1), v3(1, 0, 0), 0.3f, 0.6f, rgb);
    render_shader_eval_free(e);
}

// The group of the tests: Principled with Base Color and Roughness from the interface
static ShGroup* sg_surface_group(Scene* s, const char* name) {
    ShGroup* g = shgroup_at(s, shgroup_new(s, name));
    ShGroupSocket col = sg_sock("Cor", SOCK_COLOR, 0.5f), rough = sg_sock("Rugosidade", SOCK_FLOAT, 0.5f);
    ShGroupSocket sh = sg_sock("BSDF", SOCK_SHADER, 0);
    shgroup_iface_add(s, g, false, &col);
    shgroup_iface_add(s, g, false, &rough);
    shgroup_iface_add(s, g, true, &sh);
    int p = nodetree_add_node(g->tree, NODE_BSDF_PRINCIPLED, 0, 0);
    nodetree_link(g->tree, 0, 0, p, 0);
    nodetree_link(g->tree, 0, 1, p, 2);
    nodetree_link(g->tree, p, 0, 1, 0);
    return g;
}

// The material using it and the same written flat: with_noise feeds the color from a Noise texture
static void sg_pair(Scene* s, const ShGroup* g, NodeTree* grouped, NodeTree* flat, bool with_noise, float r, float rough) {
    for (int k = 0; k < 2; k++) {
        NodeTree* t = k ? flat : grouped;
        nodetree_init(t);
        int o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 600, 0);
        int n = k ? nodetree_add_node(t, NODE_BSDF_PRINCIPLED, 200, 0) : shgroup_add_instance(s, t, g, 200, 0);
        t->nodes[n].in[0][0] = r;
        t->nodes[n].in[0][1] = 0.4f;
        t->nodes[n].in[0][2] = 0.6f;
        t->nodes[n].in[0][3] = 1.0f;
        t->nodes[n].in[k ? 2 : 1][0] = rough;
        nodetree_link(t, n, 0, o, 0);
        if (with_noise) {
            int tex = nodetree_add_node(t, NODE_TEX_NOISE, 0, 0);
            nodetree_link(t, tex, 1, n, 0);
        }
    }
}

static void sg_emission(NodeTree* t, int* out, int* em) {
    nodetree_init(t);
    *out = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 600, 0);
    *em = nodetree_add_node(t, NODE_EMISSION, 400, 0);
    nodetree_link(t, *em, 0, *out, 0);
}

// source (RGB or Combine XYZ, 0.9 / 0.2 / 0.1) -> a group socket of type `via` -> an input of type `to`
static float sg_through(int from, int via, int to) {
    static Scene s;
    scene_init_empty(&s);
    ShGroup* g = shgroup_at(&s, shgroup_new(&s, "NG_pass"));
    ShGroupSocket k = sg_sock("Passa", via, 0);
    shgroup_iface_add(&s, g, false, &k);
    shgroup_iface_add(&s, g, true, &k);
    nodetree_link(g->tree, 0, 0, 1, 0);
    static NodeTree t;
    nodetree_init(&t);
    int src = nodetree_add_node(&t, from == SOCK_COLOR ? NODE_RGB : NODE_COMBINE_XYZ, 0, 0);
    static const float v[3] = { 0.9f, 0.2f, 0.1f };
    for (int c = 0; c < 3; c++) {
        if (from == SOCK_COLOR) t.nodes[src].value[c] = v[c];
        else t.nodes[src].in[c][0] = v[c];
    }
    int in = shgroup_add_instance(&s, &t, g, 200, 0);
    // a float consumer (Math add 0) or a color one (Gamma 1)
    int use = nodetree_add_node(&t, to == SOCK_FLOAT ? NODE_MATH : NODE_GAMMA, 400, 0);
    if (to == SOCK_FLOAT) t.nodes[use].prop[0] = MATH_ADD, t.nodes[use].in[1][0] = 0.0f;
    else t.nodes[use].in[1][0] = 1.0f;
    nodetree_link(&t, src, 0, in, 0);
    nodetree_link(&t, in, 0, use, 0);
    float rgb[3];
    sg_value(&t, use, 0, rgb);
    scene_clear(&s);
    return rgb[0];
}

static void test_shgroup_compile(void) {
    printf("Grupos de nós: o compilador achata\n");
    static Scene s;
    scene_init_empty(&s);
    ShGroup* g = sg_surface_group(&s, "NG_surf");
    static NodeTree a, b, a2, b2;
    sg_pair(&s, g, &a, &b, false, 0.2f, 0.3f);
    sg_same_program(&a, &b, "Principled constante");
    sg_pair(&s, g, &a, &b, true, 0.2f, 0.3f);
    sg_same_program(&a, &b, "com textura");
    sg_pair(&s, g, &a2, &b2, true, 0.7f, 0.9f);
    sg_same_program(&a2, &b2, "o mesmo grupo num segundo material");

    // pixel by pixel
    RenderShaderEval* ea = render_shader_eval_new(&a, RSE_MATERIAL, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    RenderShaderEval* eb = render_shader_eval_new(&b, RSE_MATERIAL, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    bool same = ea && eb;
    float sum = 0.0f;
    for (int i = 0; same && i < 16; i++) {
        float x[3], y[3];
        vec3 P = v3(0.13f * (float)i, 0.07f * (float)i, 0.2f), N = v3(0, 0, 1);
        vec3 wo = v3(0.3f, 0.1f, 0.95f);
        render_shader_eval_shade(ea, P, N, wo, 0.1f, 0.2f, x);
        render_shader_eval_shade(eb, P, N, wo, 0.1f, 0.2f, y);
        same = memcmp(x, y, sizeof x) == 0;
        sum += x[0] + x[1] + x[2];
    }
    CHECK(same && sum > 0.0f, "pixel igual nos 16 pontos (soma %.4f)", sum);
    render_shader_eval_free(ea);
    render_shader_eval_free(eb);

    // the node preview of the instance's output, and the surface color of the tree (hair roots)
    int inst = sg_find(&a, shgroup_node_type(g, SHG_ROLE_INSTANCE)), pr = sg_find(&b, NODE_BSDF_PRINCIPLED);
    SvmCompiled pa, pb;
    svm_compile_preview(&a, inst, 0, &pa, NULL, NULL);
    svm_compile_preview(&b, pr, 0, &pb, NULL, NULL);
    CHECK(sg_same(&pa, &pb), "prévia da saída da instância igual à do Principled (\"%s\")", pa.error);
    svm_compiled_free(&pa);
    svm_compiled_free(&pb);
    sg_pair(&s, g, &a2, &b2, false, 0.2f, 0.3f);
    float ca[3] = { -1, -1, -1 }, cb[3] = { -2, -2, -2 };
    bool ha = svm_compile_base_color(&a2, &pa, NULL, NULL, ca), hb2 = svm_compile_base_color(&b2, &pb, NULL, NULL, cb);
    CHECK(ha && hb2 && memcmp(ca, cb, sizeof ca) == 0, "cor da superfície através do grupo (%.3f / %.3f)", ca[0], cb[0]);
    svm_compiled_free(&pa);
    svm_compiled_free(&pb);
    svm_compile_material_surface_color(&a, &pa, NULL, NULL);
    svm_compile_material_surface_color(&b, &pb, NULL, NULL);
    CHECK(sg_same(&pa, &pb), "variante da cor da superfície (cabelo) igual");
    svm_compiled_free(&pa);
    svm_compiled_free(&pb);
    const float tint[3] = { 0.5f, 0.5f, 0.5f };
    svm_compile_material_tinted(&a, tint, &pa, NULL, NULL);
    svm_compile_material_tinted(&b, tint, &pb, NULL, NULL);
    CHECK(sg_same(&pa, &pb), "variante tingida (multidão) igual");
    svm_compiled_free(&pa);
    svm_compiled_free(&pb);

    // nested: an outer group holding the surface group, its color passing through both
    ShGroup* out2 = shgroup_at(&s, shgroup_new(&s, "NG_outer"));
    ShGroupSocket col = sg_sock("Cor", SOCK_COLOR, 0.5f), sh = sg_sock("BSDF", SOCK_SHADER, 0);
    shgroup_iface_add(&s, out2, false, &col);
    shgroup_iface_add(&s, out2, true, &sh);
    int inner = shgroup_add_instance(&s, out2->tree, g, 0, 0);
    out2->tree->nodes[inner].in[1][0] = 0.3f; // the inner roughness, a value inside the outer group
    nodetree_link(out2->tree, 0, 0, inner, 0);
    nodetree_link(out2->tree, inner, 0, 1, 0);
    sg_pair(&s, g, &a, &b, true, 0.2f, 0.3f);
    int old = sg_find(&a, shgroup_node_type(g, SHG_ROLE_INSTANCE));
    a.nodes[old].type = shgroup_node_type(out2, SHG_ROLE_INSTANCE); // socket 0 is the color in both
    sg_same_program(&a, &b, "aninhado em 2 níveis");

    // the World
    ShGroup* bg = shgroup_at(&s, shgroup_new(&s, "NG_ceu"));
    ShGroupSocket back = sg_sock("Fundo", SOCK_SHADER, 0);
    shgroup_iface_add(&s, bg, false, &col);
    shgroup_iface_add(&s, bg, true, &back);
    int bn = nodetree_add_node(bg->tree, NODE_BACKGROUND, 0, 0);
    bg->tree->nodes[bn].in[1][0] = 2.0f;
    nodetree_link(bg->tree, 0, 0, bn, 0);
    nodetree_link(bg->tree, bn, 0, 1, 0);
    for (int k = 0; k < 2; k++) {
        NodeTree* t = k ? &b2 : &a2;
        nodetree_init(t);
        int o = nodetree_add_node(t, NODE_OUTPUT_WORLD, 600, 0);
        int n = k ? nodetree_add_node(t, NODE_BACKGROUND, 200, 0) : shgroup_add_instance(&s, t, bg, 200, 0);
        t->nodes[n].in[0][0] = 0.25f, t->nodes[n].in[0][1] = 0.5f, t->nodes[n].in[0][2] = 0.75f, t->nodes[n].in[0][3] = 1.0f;
        if (k) t->nodes[n].in[1][0] = 2.0f;
        nodetree_link(t, n, 0, o, 0);
    }
    sg_world_same(&a2, &b2, "grupo no World");
    float wa[3] = { 0 }, wb[3] = { 1 };
    RenderShaderEval* w1 = render_shader_eval_new(&a2, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    RenderShaderEval* w2 = render_shader_eval_new(&b2, RSE_WORLD, -1, -1, mat4_identity(), v3(-1, -1, -1), v3(1, 1, 1));
    if (w1 && w2) render_shader_eval_world(w1, v3(0, 0, 1), wa), render_shader_eval_world(w2, v3(0, 0, 1), wb);
    CHECK(fabsf(wa[2] - 1.5f) < 1e-3f && memcmp(wa, wb, sizeof wa) == 0, "radiância do World pelo grupo (%.3f)", wa[2]);
    render_shader_eval_free(w1);
    render_shader_eval_free(w2);
    scene_clear(&s);

    // sockets of a type different from both ends convert as Blender's
    float lum = 0.2126f * 0.9f + 0.7152f * 0.2f + 0.0722f * 0.1f, avg = (0.9f + 0.2f + 0.1f) / 3.0f;
    float v = sg_through(SOCK_COLOR, SOCK_FLOAT, SOCK_COLOR);
    CHECK(fabsf(v - lum) < 1e-3f, "cor -> float -> cor: luminância (%.4f, %.4f)", v, lum);
    v = sg_through(SOCK_VECTOR, SOCK_FLOAT, SOCK_COLOR);
    CHECK(fabsf(v - avg) < 1e-3f, "vetor -> float -> cor: média (%.4f, %.4f)", v, avg);
    v = sg_through(SOCK_VECTOR, SOCK_COLOR, SOCK_FLOAT);
    CHECK(fabsf(v - lum) < 1e-3f, "vetor -> cor -> float: luminância (%.4f, %.4f)", v, lum);
    v = sg_through(SOCK_COLOR, SOCK_VECTOR, SOCK_FLOAT);
    CHECK(fabsf(v - avg) < 1e-3f, "cor -> vetor -> float: média (%.4f, %.4f)", v, avg);
    v = sg_through(SOCK_COLOR, SOCK_COLOR, SOCK_FLOAT);
    CHECK(fabsf(v - lum) < 1e-3f, "cor -> cor -> float: luminância (%.4f)", v);
    v = sg_through(SOCK_COLOR, SOCK_VECTOR, SOCK_COLOR);
    CHECK(fabsf(v - 0.9f) < 1e-4f, "cor -> vetor -> cor: os mesmos dados (%.4f)", v);

    // a constant through the group: an unlinked group output gives its own value; into an implicit socket (Normal) a
    // zero keeps the shading normal
    scene_init_empty(&s);
    ShGroup* k = shgroup_at(&s, shgroup_new(&s, "NG_const"));
    ShGroupSocket nrm = sg_sock("Normal", SOCK_VECTOR, 0), val = sg_sock("Valor", SOCK_COLOR, 0.35f);
    shgroup_iface_add(&s, k, false, &nrm);
    shgroup_iface_add(&s, k, true, &nrm);
    shgroup_iface_add(&s, k, true, &val);
    nodetree_link(k->tree, 0, 0, 1, 0);
    int o, em, o2, em2;
    sg_emission(&a, &o, &em);
    sg_emission(&b, &o2, &em2);
    int ki = shgroup_add_instance(&s, &a, k, 200, 0);
    nodetree_link(&a, ki, 1, em, 0);
    b.nodes[em2].in[0][0] = b.nodes[em2].in[0][1] = b.nodes[em2].in[0][2] = 0.35f;
    b.nodes[em2].in[0][3] = 1.0f;
    sg_same_program(&a, &b, "saída solta do grupo vira o valor");
    nodetree_init(&a), nodetree_init(&b);
    for (int q = 0; q < 2; q++) {
        NodeTree* t = q ? &b : &a;
        int mo = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 600, 0), d = nodetree_add_node(t, NODE_BSDF_DIFFUSE, 400, 0);
        nodetree_link(t, d, 0, mo, 0);
        int normal_in = node_def(NODE_BSDF_DIFFUSE)->nin - 1;
        for (int i = 0; i < node_def(NODE_BSDF_DIFFUSE)->nin; i++)
            if (strcmp(node_def(NODE_BSDF_DIFFUSE)->in[i].name, "Normal") == 0) normal_in = i;
        if (!q) {
            int n = shgroup_add_instance(&s, t, k, 200, 0);
            nodetree_link(t, n, 0, d, normal_in);
        }
    }
    sg_same_program(&a, &b, "Normal zero pelo grupo continua a normal da superfície");

    // volume through a group: only when something real feeds it
    ShGroup* vg = shgroup_at(&s, shgroup_new(&s, "NG_vol"));
    ShGroupSocket vs = sg_sock("Volume", SOCK_SHADER, 0);
    shgroup_iface_add(&s, vg, true, &vs);
    int m = scene_add_material(&s, "Vol");
    NodeTree* mt = s.materials[m].tree;
    nodetree_init(mt);
    int mo = nodetree_add_node(mt, NODE_OUTPUT_MATERIAL, 600, 0), vi = shgroup_add_instance(&s, mt, vg, 0, 0);
    nodetree_link(mt, vi, 0, mo, 1);
    CHECK(!material_has_volume(&s.materials[m]), "saída solta no grupo não é volume");
    int pv = nodetree_add_node(vg->tree, NODE_PRINCIPLED_VOLUME, 0, 0);
    nodetree_link(vg->tree, pv, 0, 1, 0);
    CHECK(material_has_volume(&s.materials[m]) && material_volume_only(&s.materials[m]), "volume através do grupo");
    sg_emission(&b, &o, &em);
    nodetree_init(&b);
    o = nodetree_add_node(&b, NODE_OUTPUT_MATERIAL, 600, 0);
    nodetree_link(&b, nodetree_add_node(&b, NODE_PRINCIPLED_VOLUME, 0, 0), 0, o, 1);
    sg_same_program(mt, &b, "material de volume pelo grupo");
    scene_clear(&s);
}

// The compile fails (magenta, with the reason) instead of hanging or overflowing
static void sg_refused(const NodeTree* t, const char* reason, const char* what) {
    SvmCompiled c;
    double t0 = tl_time_seconds();
    svm_compile_material(t, &c, false);
    double secs = tl_time_seconds() - t0;
    CHECK(!c.ok && strstr(c.error, reason) && c.code_len == 0 && c.kmat[0] == 1.0f && c.kmat[1] == 0.0f && secs < 2.0,
          "%s: recusado (\"%s\", %.3f s)", what, c.error, secs);
    svm_compiled_free(&c);
}

static void sg_use(Scene* s, NodeTree* t, const ShGroup* g) {
    nodetree_init(t);
    int o = nodetree_add_node(t, NODE_OUTPUT_MATERIAL, 600, 0), i = shgroup_add_instance(s, t, g, 0, 0);
    nodetree_link(t, i, 0, o, 0);
}

static void test_shgroup_limits(void) {
    printf("Grupos de nós: limites\n");
    static Scene s;
    scene_init_empty(&s);
    static NodeTree t;
    ShGroupSocket sh = sg_sock("BSDF", SOCK_SHADER, 0);
    // 100 nodes, three times: over NT_MAX_NODES
    ShGroup* big = shgroup_at(&s, shgroup_new(&s, "NG_grande"));
    shgroup_iface_add(&s, big, true, &sh);
    for (int i = 0; i < 100; i++) nodetree_add_node(big->tree, NODE_VALUE, 0, 0);
    sg_use(&s, &t, big);
    shgroup_add_instance(&s, &t, big, 0, 0);
    shgroup_add_instance(&s, &t, big, 0, 0);
    sg_refused(&t, "grande demais", "300 nós");
    // 17 levels deep
    ShGroup* prev = big;
    prev->tree->node_count = 2;
    for (int d = 0; d < SHG_MAX_DEPTH; d++) {
        ShGroup* up = shgroup_at(&s, shgroup_new(&s, "NG_nivel"));
        shgroup_iface_add(&s, up, true, &sh);
        int i = shgroup_add_instance(&s, up->tree, prev, 0, 0);
        nodetree_link(up->tree, i, 0, 1, 0);
        if (d == SHG_MAX_DEPTH - 2) { // 16 levels fit
            sg_use(&s, &t, up);
            SvmCompiled c;
            svm_compile_material(&t, &c, false);
            CHECK(c.ok, "16 níveis compilam (\"%s\")", c.error);
            svm_compiled_free(&c);
        }
        prev = up;
    }
    sg_use(&s, &t, prev);
    sg_refused(&t, "aninhados demais", "17 níveis");
    // two instances at each of 14 levels: 16384 groups to expand, no real node in them
    ShGroup* two = shgroup_at(&s, shgroup_new(&s, "NG_folha"));
    shgroup_iface_add(&s, two, true, &sh);
    for (int d = 0; d < 13; d++) {
        ShGroup* up = shgroup_at(&s, shgroup_new(&s, "NG_dobro"));
        shgroup_iface_add(&s, up, true, &sh);
        shgroup_add_instance(&s, up->tree, two, 0, 0);
        shgroup_add_instance(&s, up->tree, two, 0, 0);
        two = up;
    }
    sg_use(&s, &t, two);
    sg_refused(&t, "grande demais", "grupos demais para expandir");
    // a cycle written around the check (as a damaged file would)
    ShGroup* ca = shgroup_at(&s, shgroup_new(&s, "NG_x"));
    ShGroup* cb = shgroup_at(&s, shgroup_new(&s, "NG_y"));
    shgroup_iface_add(&s, ca, true, &sh);
    shgroup_iface_add(&s, cb, true, &sh);
    int i1 = shgroup_add_instance(&s, ca->tree, cb, 0, 0);
    nodetree_link(ca->tree, i1, 0, 1, 0);
    int i2 = nodetree_add_node(cb->tree, shgroup_node_type(ca, SHG_ROLE_INSTANCE), 0, 0);
    nodetree_link(cb->tree, i2, 0, 1, 0);
    sg_use(&s, &t, ca);
    sg_refused(&t, "dentro dele mesmo", "ciclo");
    const ShGroup* used[8];
    CHECK(shgroup_used(&t, used, 8) == 2 && shgroup_tree_key(&t) != 0, "grupos usados e a chave terminam num ciclo");
    Material mm = { 0 };
    mm.tree = &t;
    material_has_volume(&mm); // returns (no endless walk)
    // a group that is gone
    sg_use(&s, &t, ca);
    shgroup_remove(&s, shgroup_index(&s, ca), true);
    NodeTree* keep = malloc(sizeof *keep);
    sg_use(&s, &t, cb);
    *keep = t;
    shgroup_remove(&s, shgroup_index(&s, cb), true);
    sg_refused(keep, "ausente", "grupo ausente");
    free(keep);
    scene_clear(&s);
}

static void test_shgroup_hashes(void) {
    printf("Grupos de nós: editar o grupo muda as chaves dos materiais que o usam\n");
    static Scene s;
    scene_init_empty(&s);
    ShGroup* g = sg_surface_group(&s, "NG_surf");
    int m[3];
    static NodeTree flat;
    for (int k = 0; k < 3; k++) {
        m[k] = scene_add_material(&s, k == 0 ? "A" : k == 1 ? "B" : "Plano");
        if (k < 2) sg_pair(&s, g, s.materials[m[k]].tree, &flat, false, 0.2f + 0.1f * (float)k, 0.5f);
    }
    uint64_t pipe[3], tree[3], key = shgroup_tree_key(s.materials[m[0]].tree);
    for (int k = 0; k < 3; k++)
        pipe[k] = pipe_material_hash(&s.materials[m[k]]), tree[k] = material_tree_key(s.materials[m[k]].tree);
    uint64_t mp = matpreview_materials_key(&s), vp = vp_scene_hash(&s, false, false, NULL);
    uint64_t pv = node_preview_hash(s.materials[m[1]].tree, 0, 0, 0);
    CHECK(key != 0 && shgroup_tree_key(s.materials[m[2]].tree) == 0, "chave só em árvores com grupo");
    g->tree->nodes[1].x += 50.0f; // moving a node is not content
    g->tree->nodes[2].selected = true;
    CHECK(shgroup_tree_key(s.materials[m[0]].tree) == key, "mover e selecionar não mudam a chave");
    int p = sg_find(g->tree, NODE_BSDF_PRINCIPLED);
    g->tree->nodes[p].in[1][0] = 1.0f; // the group's Metallic
    for (int k = 0; k < 2; k++) {
        CHECK(pipe_material_hash(&s.materials[m[k]]) != pipe[k], "pipeline: material %d muda", k + 1);
        CHECK(material_tree_key(s.materials[m[k]].tree) != tree[k], "material_tree_key: material %d muda", k + 1);
    }
    CHECK(pipe_material_hash(&s.materials[m[2]]) == pipe[2] && material_tree_key(s.materials[m[2]].tree) == tree[2],
          "o material sem grupo não muda");
    CHECK(matpreview_materials_key(&s) != mp, "Prévia de material refaz");
    CHECK(vp_scene_hash(&s, false, false, NULL) != vp, "a vista renderizada reinicia");
    CHECK(node_preview_hash(s.materials[m[1]].tree, 0, 0, 0) != pv, "miniatura dos nós refaz");

    // the key does not depend on the process's uid: the same group made again elsewhere
    static Scene s2;
    scene_init_empty(&s2);
    shgroup_new(&s2, "outro"); // takes a uid
    ShGroup* g2 = sg_surface_group(&s2, "NG_surf");
    int m2 = scene_add_material(&s2, "A");
    sg_pair(&s2, g2, s2.materials[m2].tree, &flat, false, 0.2f, 0.5f);
    g->tree->nodes[p].in[1][0] = g2->tree->nodes[sg_find(g2->tree, NODE_BSDF_PRINCIPLED)].in[1][0];
    CHECK(g2->uid != g->uid && shgroup_tree_key(s2.materials[m2].tree) == shgroup_tree_key(s.materials[m[0]].tree) &&
              pipe_material_hash(&s2.materials[m2]) == pipe_material_hash(&s.materials[m[0]]),
          "chaves iguais com uids diferentes");

    // Material Preview's block compiles the group
    MatPreviewBlock block;
    bool built = matpreview_build(&s, &block);
    CHECK(built, "bloco da Prévia de material");
    if (built) matpreview_free(&block);
    scene_clear(&s2);
    scene_clear(&s);
}

// The whole render: a scene with grouped materials and World gives the same pixels as the flat one
static void test_shgroup_render(void) {
    printf("Grupos de nós: render igual ao material escrito plano\n");
    float* img[2] = { NULL, NULL };
    float* gpu[2] = { NULL, NULL };
    for (int flat = 0; flat < 2; flat++) {
        static Scene s;
        empty_scene(&s);
        int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
        scene_add_camera(&s, v3(0, -6, 2), v3(TL_DEG2RAD(72.0f), 0, 0));
        int sun = scene_add_light(&s, v3(2, -3, 4));
        (void)sun;
        ShGroup* g = sg_surface_group(&s, "NG_surf");
        static NodeTree a, b;
        sg_pair(&s, g, &a, &b, true, 0.2f, 0.4f);
        int m = scene_add_material(&s, "M");
        *s.materials[m].tree = flat ? b : a;
        object_set_material(&s.objects[cube], m);
        if (flat) shgroups_free(&s);
        RenderCamera cam;
        render_camera_from_scene(&s, render_find_camera(&s), 48, 48, &cam);
        img[flat] = cpu_image(&s, &cam, 4);
        gpu[flat] = gpu_image(&s, &cam, 4, NULL);
        scene_clear(&s);
    }
    float mean = img[0] ? image_mean(img[0], 48, 48) : -1.0f;
    // the CPU renderer's own sums differ by a last bit from run to run (the same flat scene twice too): 1e-6
    float worst = img[0] && img[1] ? 0.0f : 1.0f;
    for (int i = 0; img[0] && img[1] && i < 3 * 48 * 48; i++) worst = fmaxf(worst, fabsf(img[0][i] - img[1][i]));
    CHECK(mean > 0.0f && worst < 1e-6f, "CPU: pixels iguais (média %.4f, maior diferença %g)", mean, worst);
    if (g_gpu_ok)
        CHECK(gpu[0] && gpu[1] && memcmp(gpu[0], gpu[1], sizeof(float) * 3 * 48 * 48) == 0, "GPU: pixels iguais");
    for (int k = 0; k < 2; k++) free(img[k]), free(gpu[k]);
}

// --- G3: the groups in files, copies and exporters -------------------------------------------------------------------

#define SGF_FILE "tlender_test_shgroup.tlend"

static char* sgf_read(const char* path, size_t* len) {
    FILE* f = tl_fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char* b = malloc((size_t)n + 1);
    if (b && fread(b, 1, (size_t)n, f) != (size_t)n) n = 0;
    fclose(f);
    if (b) b[n] = '\0';
    if (len) *len = (size_t)n;
    return b;
}

static int sgf_count(const char* text, const char* what) {
    int n = 0;
    for (const char* p = text; p && (p = strstr(p, what)) != NULL; p += strlen(what)) n++;
    return n;
}

static bool sgf_load(Scene* out, const char* path) {
    char err[256] = "";
    bool ok = scene_load_file(out, NULL, path, err, sizeof err);
    if (!ok) printf("  abrir %s: %s\n", path, err);
    return ok;
}

static bool sgf_save(const Scene* s, const char* path) {
    View3D v;
    view3d_init(&v);
    char err[256] = "";
    bool ok = scene_save_file(s, &v, path, err, sizeof err);
    if (!ok) printf("  gravar %s: %s\n", path, err);
    return ok;
}

// Two trees compile to the same program (and it compiles)
static bool sgf_same_compiled(const NodeTree* x, const NodeTree* y, bool world) {
    if (!x || !y) return false;
    SvmCompiled a, b;
    if (world) svm_compile_world(x, &a, NULL, NULL), svm_compile_world(y, &b, NULL, NULL);
    else svm_compile_material(x, &a, false), svm_compile_material(y, &b, false);
    bool same = sg_same(&a, &b);
    if (!same) printf("  programas: ok %d/%d, %d/%d palavras, \"%s\" / \"%s\"\n", a.ok, b.ok, a.code_len, b.code_len, a.error, b.error);
    svm_compiled_free(&a);
    svm_compiled_free(&b);
    return same;
}

static const ShGroup* sgf_group_of(const NodeTree* t) { // the first instance's group
    for (int i = 0; t && i < t->node_count; i++)
        if (shgroup_type_role(t->nodes[i].type) == SHG_ROLE_INSTANCE) return shgroup_of_type(t->nodes[i].type);
    return NULL;
}

static ShGroup* sgf_named(Scene* s, const char* name) { return shgroup_at(s, shgroup_find(s, name)); }

// A scene with nested groups: NG_surf (made first, so the file has to put NG_in before it) uses NG_in for the
// roughness and holds an image; materials A and B use NG_surf, the World uses NG_ceu (a Sky inside). flat: what A means.
static void sgf_scene(Scene* s, NodeTree* flat) {
    scene_init_empty(s);
    ShGroup* surf = sg_surface_group(s, "NG_surf");
    ShGroup* in = shgroup_at(s, shgroup_new(s, "NG_in"));
    ShGroupSocket v = sg_sock("Valor com espaco", SOCK_FLOAT, 0.25f), r = sg_sock("Metade", SOCK_FLOAT, 0.0f);
    v.min = 0.0f, v.max = 1.0f, v.flags = SOCKF_FACTOR;
    shgroup_iface_add(s, in, false, &v);
    shgroup_iface_add(s, in, true, &r);
    int mul = nodetree_add_node(in->tree, NODE_MATH, 0, 0);
    in->tree->nodes[mul].prop[0] = MATH_MULTIPLY;
    in->tree->nodes[mul].in[1][0] = 0.5f;
    nodetree_link(in->tree, 0, 0, mul, 0);
    nodetree_link(in->tree, mul, 0, 1, 0);
    // inside NG_surf: Roughness = NG_in(interface roughness), Metallic 0.625, and an Image Texture nothing reads
    int p = sg_find(surf->tree, NODE_BSDF_PRINCIPLED);
    int ni = shgroup_add_instance(s, surf->tree, in, -100, -100);
    nodetree_link(surf->tree, 0, 1, ni, 0);
    nodetree_link(surf->tree, ni, 0, p, 2);
    surf->tree->nodes[p].in[1][0] = 0.625f;
    int tex = nodetree_add_node(surf->tree, NODE_TEX_IMAGE, -300, 0);
    snprintf(surf->tree->nodes[tex].image, sizeof surf->tree->nodes[tex].image, "%s", "C:/tl_nao_existe/grupo.png");
    snprintf(surf->tree->nodes[tex].label, sizeof surf->tree->nodes[tex].label, "%s", "Textura do grupo");
    static NodeTree grouped;
    for (int k = 0; k < 2; k++) {
        int m = scene_add_material(s, k ? "B" : "A");
        sg_pair(s, surf, &grouped, flat, false, 0.2f + 0.3f * (float)k, 0.8f);
        *s->materials[m].tree = grouped;
    }
    // the flat meaning of A: the same Math halving the roughness
    sg_pair(s, surf, &grouped, flat, false, 0.2f, 0.8f);
    int fp = sg_find(flat, NODE_BSDF_PRINCIPLED);
    flat->nodes[fp].in[1][0] = 0.625f;
    int fm = nodetree_add_node(flat, NODE_MATH, -100, -100);
    flat->nodes[fm].prop[0] = MATH_MULTIPLY;
    flat->nodes[fm].in[0][0] = 0.8f;
    flat->nodes[fm].in[1][0] = 0.5f;
    nodetree_link(flat, fm, 0, fp, 2);
    ShGroup* sky = shgroup_at(s, shgroup_new(s, "NG_ceu"));
    ShGroupSocket col = sg_sock("Cor do ceu", SOCK_COLOR, 0.0f);
    shgroup_iface_add(s, sky, true, &col);
    int sn = nodetree_add_node(sky->tree, NODE_SKY, 0, 0);
    nodetree_link(sky->tree, sn, 0, 1, 0);
    world_ensure_tree(&s->world, &s->render);
    NodeTree* w = s->world.tree;
    nodetree_init(w);
    int wo = nodetree_add_node(w, NODE_OUTPUT_WORLD, 400, 0), bg = nodetree_add_node(w, NODE_BACKGROUND, 200, 0);
    int wi = shgroup_add_instance(s, w, sky, 0, 0);
    nodetree_link(w, wi, 0, bg, 0);
    nodetree_link(w, bg, 0, wo, 0);
}

static bool sgf_same_iface(const ShGroup* a, const ShGroup* b) {
    if (!a || !b || a->nin != b->nin || a->nout != b->nout) return false;
    for (int side = 0; side < 2; side++)
        for (int i = 0; i < (side ? a->nout : a->nin); i++) {
            const ShGroupSocket* x = side ? &a->out[i] : &a->in[i];
            const ShGroupSocket* y = side ? &b->out[i] : &b->in[i];
            if (strcmp(x->name, y->name) || strcmp(x->ident, y->ident) || x->type != y->type || x->flags != y->flags ||
                memcmp(x->def, y->def, sizeof x->def) || x->min != y->min || x->max != y->max)
                return false;
        }
    return true;
}

// text with the first `from` after `after` replaced by `to`, in a new buffer (frees text)
static char* sgf_replace(char* text, const char* after, const char* from, const char* to) {
    char* a = text ? strstr(text, after) : NULL;
    char* at = a ? strstr(a, from) : NULL;
    if (!at) return text;
    size_t head = (size_t)(at - text), nf = strlen(from), nt = strlen(to), len = strlen(text);
    char* out = malloc(len - nf + nt + 1);
    if (!out) return text;
    memcpy(out, text, head);
    memcpy(out + head, to, nt);
    memcpy(out + head + nt, at + nf, len - head - nf + 1);
    free(text);
    return out;
}

static void sgf_write_text(const char* path, const char* text) {
    FILE* f = tl_fopen(path, "wb");
    if (!f) return;
    fwrite(text, 1, strlen(text), f);
    fclose(f);
}

static void test_shgroup_tlend(void) {
    printf("Grupos de nós: salvar e abrir o .tlend\n");
    static Scene s, a;
    static NodeTree flat;
    sgf_scene(&s, &flat);
    CHECK(sgf_save(&s, SGF_FILE), "salvar");
    size_t len = 0;
    char* text = sgf_read(SGF_FILE, &len);
    CHECK(text && !strncmp(text, "TLENDER 108", 11), "versão 108");
    const char* block = text ? strstr(text, "\nshgroups 3") : NULL;
    const char* mats = text ? strstr(text, "\nmaterials ") : NULL;
    const char* gin = block ? strstr(block, "\nshgroup NG_in") : NULL;
    const char* gsurf = block ? strstr(block, "\nshgroup NG_surf") : NULL;
    CHECK(block && mats && block < mats && gin && gsurf && gin < gsurf,
          "bloco shgroups antes dos materiais, folhas primeiro");
    CHECK(sgf_count(text, "\ngroup NG_surf") == 4, "instâncias e Group Input/Output gravados pelo nome (%d)",
          sgf_count(text, "\ngroup NG_surf"));
    bool ok = sgf_load(&a, SGF_FILE);
    CHECK(ok && shgroup_count(&a) == 3, "abrir: 3 grupos (%d)", ok ? shgroup_count(&a) : -1);
    if (ok && shgroup_count(&a) == 3) {
        const char* names[3] = { "NG_surf", "NG_in", "NG_ceu" };
        for (int k = 0; k < 3; k++) {
            ShGroup* x = sgf_named(&s, names[k]);
            ShGroup* y = sgf_named(&a, names[k]);
            CHECK(sgf_same_iface(x, y), "%s: interface igual", names[k]);
            CHECK(y && x->tree->node_count == y->tree->node_count && x->tree->link_count == y->tree->link_count &&
                      y->next_ident == x->next_ident,
                  "%s: nós, ligações e próximo identificador", names[k]);
            CHECK(y && shgroup_node_key(shgroup_node_type(x, 0)) == shgroup_node_key(shgroup_node_type(y, 0)),
                  "%s: mesmo conteúdo", names[k]);
        }
        CHECK(a.material_count == 2 && sgf_group_of(a.materials[0].tree) == sgf_named(&a, "NG_surf") &&
                  sgf_group_of(a.materials[1].tree) == sgf_named(&a, "NG_surf") &&
                  sgf_group_of(a.world.tree) == sgf_named(&a, "NG_ceu"),
              "materiais e World usam o mesmo grupo de antes");
        CHECK(sgf_same_compiled(a.materials[0].tree, &flat, false), "material aberto compila como o plano");
        CHECK(sgf_same_compiled(a.materials[1].tree, s.materials[1].tree, false) &&
                  sgf_same_compiled(a.world.tree, s.world.tree, true),
              "material B e World compilam igual");
        // saving what was opened gives the same groups block
        CHECK(sgf_save(&a, SGF_FILE), "salvar de novo");
        char* again = sgf_read(SGF_FILE, NULL);
        const char* b2 = again ? strstr(again, "\nshgroups 3") : NULL;
        const char* m2 = again ? strstr(again, "\nmaterials ") : NULL;
        CHECK(b2 && m2 && block && m2 - b2 == mats - block && !memcmp(b2, block, (size_t)(mats - block)),
              "ida e volta estável");
        free(again);
    }
    free(text);
    if (ok) scene_clear(&a);
    scene_clear(&s);
    // a scene without groups writes nothing new, and files of the versions before (105, 106, 107) open
    scene_init_empty(&s);
    scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    int m = scene_add_material(&s, "Velho");
    object_set_material(&s.objects[0], m);
    CHECK(sgf_save(&s, SGF_FILE), "salvar sem grupos");
    text = sgf_read(SGF_FILE, &len);
    CHECK(text && !strstr(text, "shgroups") && !strstr(text, "\ngroup "), "sem grupos: nenhum bloco novo");
    for (int version = 105; text && version <= 107; version++) {
        char head[16];
        snprintf(head, sizeof head, "TLENDER %d", version);
        memcpy(text, head, 11);
        sgf_write_text(SGF_FILE, text);
        bool old = sgf_load(&a, SGF_FILE);
        CHECK(old && a.material_count == m + 1 && a.object_count == 1 && shgroup_count(&a) == 0, "arquivo v%d abre", version);
        if (old) scene_clear(&a);
    }
    free(text);
    scene_clear(&s);
    // a damaged file: the group of an instance is missing (an empty one takes its place, the nodes stay), and a group
    // that holds itself is refused
    sgf_scene(&s, &flat);
    CHECK(sgf_save(&s, SGF_FILE), "salvar para estragar");
    text = sgf_read(SGF_FILE, &len);
    text = sgf_replace(text, "\nmaterials ", "\ngroup NG_surf", "\ngroup NG_sumido");
    text = sgf_replace(text, "\nshgroup NG_surf", "\ngroup NG_in", "\ngroup NG_surf");
    if (text) {
        sgf_write_text(SGF_FILE, text);
        bool bad = sgf_load(&a, SGF_FILE);
        CHECK(bad, "arquivo estragado abre");
        if (bad) {
            CHECK(a.materials[0].tree->node_count == s.materials[0].tree->node_count && sgf_named(&a, "NG_sumido"),
                  "grupo ausente vira grupo vazio, os nós ficam");
            ShGroup* y = sgf_named(&a, "NG_surf");
            bool self_instance = false;
            for (int i = 0; y && i < y->tree->node_count; i++)
                self_instance |= y->tree->nodes[i].type == shgroup_node_type(y, SHG_ROLE_INSTANCE);
            CHECK(y && !self_instance, "grupo dentro dele mesmo recusado ao abrir");
            scene_clear(&a);
        }
        free(text);
    }
    scene_clear(&s);
    tl_remove_file(SGF_FILE);
}

typedef struct SgfPath {
    const char* want;
    int seen;
} SgfPath;
static void sgf_ext_fn(void* user, ExtRef* r) {
    SgfPath* p = user;
    if (strcmp(r->path, p->want) == 0) p->seen++;
}

static void test_shgroup_copies(void) {
    printf("Grupos de nós: juntar, copiar entre cenas, imagens e exportadores\n");
    static Scene s, a, b;
    static NodeTree flat;
    sgf_scene(&s, &flat);
    // external data and the image list see the images inside the groups
    SgfPath want = { "C:/tl_nao_existe/grupo.png", 0 };
    extdata_foreach(&s, sgf_ext_fn, &want);
    CHECK(want.seen >= 1, "extdata passa pelas árvores dos grupos");
    imagelib_sync(&s);
    int li = imagelib_find(&s, "C:/tl_nao_existe/grupo.png");
    CHECK(li >= 0 && s.images[li].users == 1, "imagelib conta a imagem do grupo");
    if (li >= 0) {
        imagelib_replace(&s, li, "C:/tl_nao_existe/outra.png");
        ShGroup* g = sgf_named(&s, "NG_surf");
        CHECK(!strcmp(g->tree->nodes[sg_find(g->tree, NODE_TEX_IMAGE)].image, "C:/tl_nao_existe/outra.png"),
              "trocar a imagem muda o nó dentro do grupo");
    }
    // PBR (glTF, OBJ, FBX, USD and MaterialX read materials through it)
    Material fm = s.materials[0];
    fm.tree = &flat;
    IoPbr p, q;
    io_pbr_from_material(&s.materials[0], &p);
    io_pbr_from_material(&fm, &q);
    CHECK(p.approximated == q.approximated && fabsf(p.base_color[0] - q.base_color[0]) < 1e-6f &&
              fabsf(p.metallic - 0.625f) < 1e-6f,
          "PBR através do grupo (metallic %.3f, aproximado %d)", p.metallic, p.approximated);

    // merging a file whose group names are taken
    char err[256] = "";
    CHECK(sgf_save(&s, SGF_FILE), "salvar para juntar");
    scene_init_empty(&b);
    shgroup_new(&b, "NG_surf");
    if (sgf_load(&a, SGF_FILE)) {
        CHECK(io_scene_merge(&b, &a, NULL), "juntar");
        scene_clear(&a);
        ShGroup* moved = sgf_named(&b, "NG_surf.001");
        CHECK(moved && sgf_named(&b, "NG_in") && shgroup_count(&b) == 4 && b.material_count == 2,
              "grupos juntados com nome único (%d)", shgroup_count(&b));
        CHECK(moved && b.material_count == 2 && sgf_group_of(b.materials[0].tree) == moved &&
                  sgf_group_of(b.materials[1].tree) == moved,
              "as instâncias seguem o NG_surf.001");
        CHECK(b.material_count == 2 && sgf_same_compiled(b.materials[0].tree, &flat, false), "compila igual depois de juntar");
    }
    scene_clear(&b);

    // extract objects (copy objects, scene transfer): the groups come along, the source may go
    int cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    object_set_material(&s.objects[cube], 0);
    CHECK(scene_extract_objects(&s, NULL, &a), "extrair");
    CHECK(shgroup_count(&a) == 2 && a.material_count == 1 && sgf_group_of(a.materials[0].tree) == sgf_named(&a, "NG_surf"),
          "só os grupos usados vão junto, na outra cena (%d)", shgroup_count(&a));
    scene_clear(&s);
    CHECK(a.material_count == 1 && sgf_same_compiled(a.materials[0].tree, &flat, false),
          "a cópia compila sem a cena de origem");
    // paste: as the materials, the groups are appended
    for (int i = 0; i < a.object_count; i++) a.objects[i].selected = true;
    CHECK(clipboard_objects_copy(&a, NULL, err, sizeof err) == 1, "copiar objeto (%s)", err);
    CHECK(clipboard_objects_paste(&a, NULL, err, sizeof err) == 1, "colar (%s)", err);
    CHECK(a.material_count == 2 && sgf_group_of(a.materials[1].tree) && sgf_same_compiled(a.materials[1].tree, &flat, false),
          "o material colado compila igual");

    // Copy Material / Paste Material into another scene, after the source is gone
    CHECK(clipboard_material_copy(&a.materials[0]), "copiar material");
    clipboard_objects_wait();
    scene_clear(&a);
    scene_init_empty(&b);
    int m = scene_add_material(&b, "Alvo"), m2 = scene_add_material(&b, "Alvo2");
    CHECK(clipboard_material_paste(&b, &b.materials[m]), "colar material em outra cena");
    CHECK(shgroup_count(&b) == 2 && sgf_same_compiled(b.materials[m].tree, &flat, false), "os grupos foram junto (%d)",
          shgroup_count(&b));
    CHECK(clipboard_material_paste(&b, &b.materials[m2]) && shgroup_count(&b) == 2 &&
              sgf_group_of(b.materials[m2].tree) == sgf_group_of(b.materials[m].tree),
          "colar de novo reaproveita o grupo igual (%d)", shgroup_count(&b));
    // a different group with the same name is not reused
    ShGroup* gs = sgf_named(&b, "NG_surf");
    if (gs) gs->tree->nodes[sg_find(gs->tree, NODE_BSDF_PRINCIPLED)].in[1][0] = 0.125f;
    CHECK(clipboard_material_paste(&b, &b.materials[m2]) && sgf_named(&b, "NG_surf.001") &&
              sgf_group_of(b.materials[m2].tree) == sgf_named(&b, "NG_surf.001") &&
              sgf_same_compiled(b.materials[m2].tree, &flat, false),
          "grupo diferente com o mesmo nome entra como NG_surf.001");
    clipboard_free();
    scene_clear(&b);

    // the .blend export (no groups there yet: flattened) and the Rivora Engine export
    sgf_scene(&s, &flat);
    cube = scene_add_primitive(&s, PRIM_CUBE, v3(0, 0, 0));
    object_set_material(&s.objects[cube], 0);
    BlendExportOptions bo;
    blend_export_options_default(&bo);
    BlendExportReport rep;
    memset(&rep, 0, sizeof rep);
    CHECK(blend_export_file(&s, "tlender_test_shgroup.blend", &bo, &rep, err, sizeof err), "exportar .blend (%s)", err);
    scene_init_empty(&b);
    BlendImportOptions io;
    blend_import_options_default(&io);
    static BlendImport imp;
    memset(&imp, 0, sizeof imp);
    CHECK(blend_import_file(&b, "tlender_test_shgroup.blend", &io, &imp, err, sizeof err), "importar o .blend (%s)", err);
    blend_import_free(&imp);
    int found = -1;
    for (int i = 0; i < b.material_count; i++)
        if (!strcmp(b.materials[i].name, "A")) found = i;
    CHECK(found >= 0, "material A no .blend");
    if (found >= 0) {
        io_pbr_from_material(&b.materials[found], &p);
        CHECK(fabsf(p.metallic - 0.625f) < 1e-4f && fabsf(p.base_color[0] - 0.2f) < 1e-4f,
              "o .blend leva o material achatado (metallic %.3f, aproximado %d)", p.metallic, p.approximated);
    }
    scene_clear(&b);
    TlendEngineOptions eo;
    tlend_engine_options_default(&eo);
    eo.bakes = false;
    IoReport er;
    memset(&er, 0, sizeof er);
    CHECK(tlend_engine_export(&s, SGF_FILE, &eo, &er, err, sizeof err), "exportar para o motor (%s)", err);
    char* text = sgf_read(SGF_FILE, NULL);
    CHECK(text && !strstr(text, "shgroups") && !strstr(text, "ShaderNodeGroup") && !strstr(text, "NodeGroupInput") &&
              strstr(text, "ShaderNodeBsdfPrincipled"),
          "o arquivo do motor vai achatado");
    free(text);
    // a Sky inside a group of the World is seen by sky.c
    CHECK(sky_scene_key(&s) != 0, "sky.c vê o Céu dentro do grupo");
    scene_clear(&s);
    tl_remove_file(SGF_FILE);
    tl_remove_file("tlender_test_shgroup.blend");
}

static int test_shgroup_main(void) {
    char err[256] = "";
    g_gpu_ok = test_gpu_device(err, sizeof err);
    if (!g_gpu_ok) printf("  (sem GPU: %s)\n", err);
    test_shgroup_data();
    test_shgroup_compile();
    test_shgroup_limits();
    test_shgroup_hashes();
    test_shgroup_tlend();
    test_shgroup_copies();
    test_shgroup_render();
    if (g_gpu_ok) {
        rt_device_release(&g_gpu);
        gpu_device_destroy(&g_gpu);
        g_gpu_ok = false;
    }
    printf("\n%d verificações, %d falha(s)\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}

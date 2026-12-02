// Shader Editor tools (2026-10-22): Color Ramp stops, Node Wrangler (texture setups, merge, swap, lazy connect,
// preview, detach, delete with reconnect...) and the search history / suggestions with their userpref.ini line.
// Included by test_core.c; `tlender_tests nodes` runs only these.
#include "node_search.h"
#include "node_wrangler.h"
#include "node_layout.h"

static bool nt_linked(const NodeTree* t, int from, int from_sock, int to, int to_sock) {
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* k = &t->links[l];
        if (k->from == from && k->from_sock == from_sock && k->to == to && k->to_sock == to_sock) return true;
    }
    return false;
}

static int nt_source(const NodeTree* t, int to, int to_sock) { // the node feeding an input, -1 when free
    int l = nodetree_input_link(t, to, to_sock);
    return l < 0 ? -1 : t->links[l].from;
}

static int nt_count(const NodeTree* t, int type) {
    int c = 0;
    for (int i = 0; i < t->node_count; i++) c += t->nodes[i].type == type;
    return c;
}

static int nt_find(const NodeTree* t, int type) {
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == type) return i;
    return -1;
}

static void nt_select(NodeTree* t, int a, int b) {
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = i == a || i == b;
}

static bool near4(const float* a, float r, float g, float b, float al) {
    return fabsf(a[0] - r) < 1e-5f && fabsf(a[1] - g) < 1e-5f && fabsf(a[2] - b) < 1e-5f && fabsf(a[3] - al) < 1e-5f;
}

static void test_nodes_ramp(void) {
    printf("\n[nodes: rampa de cor]\n");
    Node n;
    node_init(&n, NODE_COLOR_RAMP);
    float c[4];
    node_ramp_eval(&n, 0.25f, c);
    CHECK(near4(c, 0.25f, 0.25f, 0.25f, 1.0f), "linear: preto a branco, 0,25 -> %.3f", c[0]);
    // "+" between the active stop (0) and the next: at 0.5, with the ramp's color there; the ramp doesn't change.
    int i = node_ramp_add_button(&n);
    CHECK(i == 1 && n.ramp_count == 3 && fabsf(n.ramp[1][0] - 0.5f) < 1e-6f && node_ramp_active(&n) == 1,
          "+ põe uma parada no meio e a deixa ativa (%d, %.2f)", i, n.ramp[1][0]);
    node_ramp_eval(&n, 0.25f, c);
    CHECK(near4(c, 0.25f, 0.25f, 0.25f, 1.0f) && fabsf(n.ramp[1][1] - 0.5f) < 1e-6f, "a nova parada não muda a rampa");
    // Make the middle red; drag the white one past it: it keeps its color and goes before it in the order.
    n.ramp[1][1] = 1.0f;
    n.ramp[1][2] = n.ramp[1][3] = 0.0f;
    int j = node_ramp_move(&n, 2, 0.4f);
    CHECK(j == 1 && n.ramp[1][0] == 0.4f && n.ramp[1][2] == 1.0f && n.ramp[2][2] == 0.0f && node_ramp_active(&n) == 1,
          "arrastar passa da outra parada e troca de lugar (índice %d)", j);
    j = node_ramp_move(&n, 1, 1.7f);
    CHECK(j == 2 && n.ramp[2][0] == 1.0f && n.ramp[2][2] == 1.0f, "presa em 1 (índice %d)", j);
    j = node_ramp_move(&n, 1, 0.3f);
    CHECK(j == 1 && fabsf(n.ramp[1][0] - 0.3f) < 1e-6f && n.ramp[1][1] == 1.0f, "o vermelho em 0,3 (índice %d)", j);
    // Ctrl+click: a stop at the mouse with the ramp's color there.
    int k = node_ramp_add(&n, 0.65f);
    float expect[4];
    float t = (0.65f - 0.3f) / 0.7f;
    expect[0] = 1.0f;
    expect[1] = expect[2] = t;
    CHECK(k == 2 && fabsf(n.ramp[2][1] - expect[0]) < 1e-5f && fabsf(n.ramp[2][2] - expect[1]) < 1e-5f,
          "Ctrl+clique adiciona com a cor do ponto (%.3f %.3f)", n.ramp[2][1], n.ramp[2][2]);
    CHECK(node_ramp_remove(&n, 2) && n.ramp_count == 3 && node_ramp_active(&n) == 1, "remover: a anterior fica ativa");
    // Flip and distribute (Blender's colorband_flip / distribute).
    node_ramp_flip(&n);
    CHECK(n.ramp[0][0] == 0.0f && n.ramp[0][1] == 1.0f && n.ramp[0][2] == 1.0f && fabsf(n.ramp[1][0] - 0.7f) < 1e-6f &&
              n.ramp[2][1] == 0.0f && node_ramp_active(&n) == 1,
          "inverter: posições espelhadas, ordem e ativa trocadas");
    node_ramp_distribute(&n, true);
    CHECK(n.ramp[0][0] == 0.0f && fabsf(n.ramp[1][0] - 0.5f) < 1e-6f && n.ramp[2][0] == 1.0f, "distribuir igualmente: i/(n-1)");
    node_ramp_distribute(&n, false);
    CHECK(fabsf(n.ramp[1][0] - 1.0f / 3.0f) < 1e-6f && fabsf(n.ramp[2][0] - 2.0f / 3.0f) < 1e-6f, "da esquerda: i/n");
    while (node_ramp_remove(&n, 0)) {
    }
    CHECK(n.ramp_count == 1 && !node_ramp_remove(&n, 0), "fica ao menos uma parada");
    for (int q = 0; q < RAMP_MAX_STOPS; q++) node_ramp_add(&n, (float)q / RAMP_MAX_STOPS);
    CHECK(n.ramp_count == RAMP_MAX_STOPS && node_ramp_add(&n, 0.5f) < 0, "no máximo %d paradas", RAMP_MAX_STOPS);
    node_ramp_reset(&n);
    CHECK(n.ramp_count == 2 && n.ramp[1][1] == 1.0f, "restaurar: preto e branco");
    // Constant and Ease against the kernel's formulas.
    n.prop[0] = RAMP_CONSTANT;
    node_ramp_eval(&n, 0.9f, c);
    CHECK(c[0] == 0.0f, "constante: a parada de antes");
    n.prop[0] = RAMP_EASE;
    node_ramp_eval(&n, 0.25f, c);
    CHECK(fabsf(c[0] - 0.15625f) < 1e-6f, "suave: smoothstep (%.5f)", c[0]);
}

static NodeTree* nt_new(void) {
    NodeTree* t = malloc(sizeof *t);
    nodetree_default_material(t); // 0 Principled BSDF -> 1 Material Output
    return t;
}

static void test_nodes_texture_setup(void) {
    printf("\n[nodes: Node Wrangler, texturas]\n");
    NodeTree* t = nt_new();
    nt_select(t, 0, -1);
    int done = nw_add_texture_setup(t);
    int img = nt_find(t, NODE_TEX_IMAGE), map = nt_find(t, NODE_MAPPING), tc = nt_find(t, NODE_TEX_COORD);
    CHECK(done == 1 && img >= 0 && map >= 0 && tc >= 0 && t->node_count == 5, "Ctrl+T no Principled: imagem, mapeamento e coordenadas");
    CHECK(nt_linked(t, img, 0, 0, nw_input(NODE_BSDF_PRINCIPLED, "Base Color")), "a imagem na 1ª entrada livre (Cor base)");
    CHECK(nt_linked(t, map, 0, img, nw_input(NODE_TEX_IMAGE, "Vector")) &&
              nt_linked(t, tc, nw_output(NODE_TEX_COORD, "UV"), map, nw_input(NODE_MAPPING, "Vector")),
          "UV -> Mapeamento -> Vetor da imagem");
    CHECK(t->nodes[tc].x < t->nodes[map].x && t->nodes[map].x < t->nodes[img].x && t->nodes[img].x < t->nodes[0].x &&
              t->active == img && !t->nodes[0].selected,
          "da esquerda para a direita, a imagem ativa");
    // Again: Base Color is taken, the next free input (Metallic) gets one.
    nt_select(t, 0, -1);
    nw_add_texture_setup(t);
    CHECK(nt_count(t, NODE_TEX_IMAGE) == 2 && nt_source(t, 0, nw_input(NODE_BSDF_PRINCIPLED, "Metallic")) >= 0,
          "de novo: a próxima entrada livre (Metálico)");
    // On a procedural texture: Mapping + Generated, no image.
    nodetree_default_material(t);
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, -400, 0);
    nt_select(t, noise, -1);
    nw_add_texture_setup(t);
    tc = nt_find(t, NODE_TEX_COORD);
    map = nt_find(t, NODE_MAPPING);
    CHECK(nt_count(t, NODE_TEX_IMAGE) == 0 && nt_linked(t, map, 0, noise, 0) &&
              nt_linked(t, tc, nw_output(NODE_TEX_COORD, "Generated"), map, 0),
          "textura procedural: Gerado -> Mapeamento -> ruído");
    free(t);
}

static void test_nodes_principled_setup(void) {
    printf("\n[nodes: Node Wrangler, texturas do Principled]\n");
    // The add-on's matching, run in Blender 5.1 (tools/nw_match_ref.py): the file of each socket in its order.
    static const char* sets[][7] = {
        { "Bricks054_2K-PNG_Color.png", "Bricks054_2K-PNG_Roughness.png", "Bricks054_2K-PNG_NormalGL.png",
          "Bricks054_2K-PNG_NormalDX.png", "Bricks054_2K-PNG_Displacement.png", "Bricks054_2K-PNG_AmbientOcclusion.png", NULL },
        { "WallTexture_diff_2k.002.jpg", "WallTexture_rough_2k.002.jpg", "WallTexture_nor_gl_2k.002.jpg",
          "WallTexture_metal_2k.002.jpg", "WallTexture_bump_2k.002.jpg", NULL },
        { "rock_albedo.png", "rock_gloss.png", "rock_height.png", "rock_spec.png", "rock_emission.png", "rock_opacity.png", NULL },
        { "MetalPlates_BaseColor.jpg", "MetalPlates_Metalness.jpg", "MetalPlates_Roughness.jpg", "MetalPlates_Normal.jpg", NULL },
        { "a.png", "b_color.png", NULL },
        { "texture.png", NULL },
    };
    static const int ref[][NW_TEXTURE_SOCKETS] = {
        { 4, 0, -1, -1, 1, -1, 2, -1, -1, -1, 5 },  { -1, 0, 3, -1, 1, 4, 2, -1, -1, -1, -1 },
        { 2, 0, -1, 3, 1, -1, -1, -1, 4, 5, -1 },   { -1, 0, 1, -1, 2, -1, 3, -1, -1, -1, -1 },
        { -1, 1, -1, -1, -1, -1, -1, -1, -1, -1, -1 }, { -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1 },
    };
    for (int s = 0; s < 6; s++) {
        int count = 0;
        while (sets[s][count]) count++;
        int got[NW_TEXTURE_SOCKETS];
        nw_match_textures(sets[s], count, got);
        bool same = true;
        for (int k = 0; k < NW_TEXTURE_SOCKETS; k++) same = same && got[k] == ref[s][k];
        CHECK(same, "nomes do conjunto %d como o Node Wrangler do Blender 5.1", s);
    }
    NodeTree* t = nt_new();
    t->active = 0;
    int used = nw_principled_setup(t, sets[0], 6);
    int bsdf = 0;
    int base = nt_source(t, bsdf, nw_input(NODE_BSDF_PRINCIPLED, "Base Color"));
    int rough = nt_source(t, bsdf, nw_input(NODE_BSDF_PRINCIPLED, "Roughness"));
    int nmap = nt_source(t, bsdf, nw_input(NODE_BSDF_PRINCIPLED, "Normal"));
    int out = nodetree_output_node(t), disp = nt_source(t, out, nw_input(NODE_OUTPUT_MATERIAL, "Displacement"));
    CHECK(used == 5 && base >= 0 && strstr(t->nodes[base].image, "_Color") && t->nodes[base].prop[2] == IMAGE_COLORSPACE_SRGB,
          "Cor base com a imagem de cor em sRGB (%d usadas)", used);
    CHECK(rough >= 0 && strstr(t->nodes[rough].image, "Roughness") && t->nodes[rough].prop[2] == IMAGE_COLORSPACE_NONCOLOR,
          "rugosidade em Non-Color");
    CHECK(nmap >= 0 && t->nodes[nmap].type == NODE_NORMAL_MAP &&
              strstr(t->nodes[nt_source(t, nmap, nw_input(NODE_NORMAL_MAP, "Color"))].image, "NormalGL"),
          "mapa normal (OpenGL; o DirectX fica de fora)");
    CHECK(disp >= 0 && t->nodes[disp].type == NODE_DISPLACEMENT &&
              strstr(t->nodes[nt_source(t, disp, nw_input(NODE_DISPLACEMENT, "Height"))].image, "Displacement"),
          "deslocamento na saída do material");
    int map = nt_find(t, NODE_MAPPING), linked = 0;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_TEX_IMAGE) linked += nt_linked(t, map, 0, i, 0);
    CHECK(nt_count(t, NODE_TEX_IMAGE) == 5 && linked == 5 && nt_find(t, NODE_TEX_COORD) >= 0, "um mapeamento para as 5 imagens");
    CHECK(strcmp(t->nodes[base].label, "Base Color") == 0, "rótulo com o nome da entrada");
    // A gloss map goes through an Invert; a bump map through a Bump node into Normal.
    nodetree_default_material(t);
    t->active = 0;
    const char* gloss[] = { "rock_albedo.png", "rock_gloss.png" };
    nw_principled_setup(t, gloss, 2);
    rough = nt_source(t, 0, nw_input(NODE_BSDF_PRINCIPLED, "Roughness"));
    CHECK(rough >= 0 && t->nodes[rough].type == NODE_INVERT, "brilho (gloss) invertido para a rugosidade");
    nodetree_default_material(t);
    t->active = 0;
    nw_principled_setup(t, sets[1], 5);
    int bump = nt_source(t, 0, nw_input(NODE_BSDF_PRINCIPLED, "Normal"));
    CHECK(bump >= 0 && t->nodes[bump].type == NODE_BUMP && t->nodes[nt_source(t, bump, nw_input(NODE_BUMP, "Normal"))].type == NODE_NORMAL_MAP,
          "relevo na Normal, o mapa normal na Normal do relevo");
    t->active = 1; // the output
    CHECK(nw_principled_setup(t, sets[0], 6) == -1, "sem BSDF Principled ativo: recusa");
    free(t);
}

static void test_nodes_merge_swap(void) {
    printf("\n[nodes: Node Wrangler, juntar e trocar]\n");
    NodeTree* t = nt_new();
    int a = nodetree_add_node(t, NODE_TEX_NOISE, -600, -100), b = nodetree_add_node(t, NODE_TEX_CHECKER, -600, 200);
    int base = nw_input(NODE_BSDF_PRINCIPLED, "Base Color");
    nodetree_link(t, a, 0, 0, base); // the add-on moves the links of the first output only
    nt_select(t, a, b);
    // Noise's first output is Fac (a value), Checker's Color: mixed together through a Mix (color).
    int added = nw_merge(t, NW_MERGE_MIX, NW_MERGE_AUTO);
    int mix = nt_find(t, NODE_MIX);
    CHECK(added == 1 && mix >= 0 && t->nodes[mix].prop[0] == MIX_DATA_COLOR && t->nodes[mix].prop[1] == BLEND_MIX,
          "Ctrl+0: um Misturar (cor)");
    CHECK(nt_linked(t, a, 0, mix, nw_input(NODE_MIX, "A_Color")) && nt_linked(t, b, 0, mix, nw_input(NODE_MIX, "B_Color")),
          "o de cima em A, o outro em B");
    CHECK(nt_source(t, 0, base) == mix && t->active == mix, "a mistura assume a ligação do de cima");
    CHECK(t->nodes[mix].x > t->nodes[a].x + 150 && !t->nodes[a].selected, "à direita dos nodes, que saem da seleção");
    // Values: Math with the operation; three nodes make a chain of two.
    nodetree_default_material(t);
    int v[3];
    for (int k = 0; k < 3; k++) v[k] = nodetree_add_node(t, NODE_VALUE, -400, 100.0f * k);
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = t->nodes[i].type == NODE_VALUE;
    added = nw_merge(t, NW_MERGE_MULTIPLY, NW_MERGE_AUTO);
    int m1 = -1, m2 = -1;
    for (int i = 0; i < t->node_count; i++)
        if (t->nodes[i].type == NODE_MATH) {
            if (m1 < 0) m1 = i;
            else m2 = i;
        }
    CHECK(added == 2 && m1 >= 0 && m2 >= 0 && t->nodes[m1].prop[0] == MATH_MULTIPLY, "Ctrl+*: dois Matemática (multiplicar)");
    CHECK(nt_linked(t, v[0], 0, m2, 0) && nt_linked(t, v[1], 0, m2, 1) && nt_linked(t, m2, 0, m1, 0) && nt_linked(t, v[2], 0, m1, 1),
          "cadeia: (v0 * v1) * v2");
    // Shaders: Mix Shader, taking over the BSDF's Surface link.
    nodetree_default_material(t);
    int em = nodetree_add_node(t, NODE_EMISSION, -200, 300);
    nt_select(t, 0, em);
    nw_merge(t, NW_MERGE_MIX, NW_MERGE_AUTO);
    int ms = nt_find(t, NODE_MIX_SHADER);
    CHECK(ms >= 0 && nt_source(t, 1, 0) == ms && nt_linked(t, 0, 0, ms, 1) && nt_linked(t, em, 0, ms, 2),
          "shaders: Misturar shader na Superfície");
    nodetree_default_material(t);
    em = nodetree_add_node(t, NODE_EMISSION, -200, 300);
    nt_select(t, 0, em);
    nw_merge(t, NW_MERGE_ADD, NW_MERGE_AUTO);
    CHECK(nt_count(t, NODE_ADD_SHADER) == 1 && nt_source(t, 1, 0) == nt_find(t, NODE_ADD_SHADER), "Ctrl++ em shaders: Somar shader");
    nodetree_default_material(t);
    v[0] = nodetree_add_node(t, NODE_VALUE, -400, 0);
    v[1] = nodetree_add_node(t, NODE_VALUE, -400, 100);
    nt_select(t, v[0], v[1]);
    nw_merge(t, NW_MERGE_SUBTRACT, NW_MERGE_COLOR);
    mix = nt_find(t, NODE_MIX);
    CHECK(mix >= 0 && t->nodes[mix].prop[1] == BLEND_SUB && t->nodes[mix].in[0][0] == 1.0f, "Ctrl+Alt+-: Misturar (subtrair), fator 1");
    nt_select(t, 0, -1);
    CHECK(nw_merge(t, NW_MERGE_LESS_THAN, NW_MERGE_AUTO) == 0, "shader com menor que: nada");

    // Swap Links: two nodes swap their outputs' links.
    nodetree_default_material(t);
    a = nodetree_add_node(t, NODE_TEX_NOISE, -600, -100);
    b = nodetree_add_node(t, NODE_TEX_CHECKER, -600, 200);
    int rough = nw_input(NODE_BSDF_PRINCIPLED, "Roughness");
    nodetree_link(t, a, 0, 0, base);
    nodetree_link(t, b, 0, 0, rough);
    nt_select(t, a, b);
    CHECK(nw_swap_links(t) && nt_linked(t, b, 0, 0, base) && nt_linked(t, a, 0, 0, rough), "Alt+S: dois nodes trocam as ligações");
    // One node: its two linked inputs of a type swap their sources.
    int mixn = nodetree_add_node(t, NODE_MIX, -200, 400);
    int ac = nw_input(NODE_MIX, "A_Color"), bc = nw_input(NODE_MIX, "B_Color");
    nodetree_link(t, a, nw_output(NODE_TEX_NOISE, "Color"), mixn, ac);
    nodetree_link(t, b, nw_output(NODE_TEX_CHECKER, "Color"), mixn, bc);
    nt_select(t, mixn, -1);
    CHECK(nw_swap_links(t) && nt_source(t, mixn, ac) == b && nt_source(t, mixn, bc) == a, "um node: A e B trocam");
    free(t);
}

static void test_nodes_lazy_preview(void) {
    printf("\n[nodes: Node Wrangler, ligar, pré-visualizar, separar]\n");
    NodeTree* t = nt_new();
    int img = nodetree_add_node(t, NODE_TEX_IMAGE, -500, 0);
    // autolink: no Principled input is called "Color", but Alpha -> Alpha matches by name (as in the add-on).
    CHECK(nw_lazy_connect(t, img, 0) && nt_linked(t, img, 1, 0, nw_input(NODE_BSDF_PRINCIPLED, "Alpha")),
          "Alt+arrastar imagem -> Principled: Alfa no Alfa (pelo nome)");
    int inv = nodetree_add_node(t, NODE_INVERT, -250, 0);
    CHECK(nw_lazy_connect(t, img, inv) && nt_linked(t, img, 0, inv, nw_input(NODE_INVERT, "Color")), "Cor na Cor do Inverter");
    CHECK(nw_lazy_connect(t, inv, 0) && nt_linked(t, inv, 0, 0, nw_input(NODE_BSDF_PRINCIPLED, "Base Color")),
          "sem nome igual: a 1ª livre do mesmo tipo (Cor base)");
    CHECK(!nw_lazy_connect(t, 0, img), "shader para uma imagem: nada");
    int mixed = nw_lazy_mix(t, img, inv);
    CHECK(mixed == 1 && nt_count(t, NODE_MIX) == 1, "Ctrl+Shift+arrastar: um Misturar");

    // Preview: an Emission viewer into the Surface, cycling the outputs; a shader removes it.
    nodetree_default_material(t);
    img = nodetree_add_node(t, NODE_TEX_IMAGE, -500, 0);
    CHECK(nw_preview(t, img), "pré-visualizar a imagem");
    int view = nt_find(t, NODE_EMISSION);
    CHECK(view >= 0 && strcmp(t->nodes[view].label, NW_VIEWER_LABEL) == 0 && nt_linked(t, img, 0, view, 0) &&
              nt_source(t, 1, 0) == view,
          "Cor -> Emissão (visualizador) -> Superfície");
    nw_preview(t, img);
    CHECK(nt_linked(t, img, 1, view, 0), "de novo: a próxima saída (Alfa)");
    nw_preview(t, img);
    CHECK(nt_linked(t, img, 0, view, 0), "e volta para a Cor");
    nw_preview(t, 0);
    CHECK(nt_count(t, NODE_EMISSION) == 0 && nt_source(t, 1, 0) == 0, "o Principled de volta, o visualizador some");
    CHECK(!nw_preview(t, 1), "a própria saída: nada");
    nodetree_init(t);
    int noise = nodetree_add_node(t, NODE_TEX_NOISE, 0, 0);
    CHECK(nw_preview(t, noise) && nodetree_output_node(t) >= 0, "sem saída: cria a Saída do material");

    // Delete with reconnect: Image -> Invert -> Principled loses the Invert, Image goes to the Principled.
    nodetree_default_material(t);
    img = nodetree_add_node(t, NODE_TEX_IMAGE, -500, 0);
    inv = nodetree_add_node(t, NODE_INVERT, -250, 0);
    int bc = nw_input(NODE_BSDF_PRINCIPLED, "Base Color");
    nodetree_link(t, img, 0, inv, nw_input(NODE_INVERT, "Color"));
    nodetree_link(t, inv, 0, 0, bc);
    nt_select(t, inv, -1);
    CHECK(nw_delete_reconnect(t) == 1 && nt_count(t, NODE_INVERT) == 0 && nt_linked(t, img, 0, 0, bc), "Ctrl+X: religa através");
    // Detach outputs: the copy keeps the input, the original's output goes back to its source.
    inv = nodetree_add_node(t, NODE_INVERT, -250, 0);
    nodetree_link(t, img, 0, inv, nw_input(NODE_INVERT, "Color"));
    nodetree_link(t, inv, 0, 0, bc);
    nt_select(t, inv, -1);
    CHECK(nw_detach_outputs(t) == 1, "Shift+Alt+D: uma cópia");
    inv = nt_find(t, NODE_INVERT);
    CHECK(nt_count(t, NODE_INVERT) == 1 && nt_linked(t, img, 0, inv, nw_input(NODE_INVERT, "Color")) && nt_linked(t, img, 0, 0, bc) &&
              t->nodes[inv].selected,
          "a cópia com a entrada, a saída solta");
    // Delete unused: nodes that lead nowhere.
    nodetree_add_node(t, NODE_VALUE, 0, 400);
    int removed = nw_delete_unused(t);
    CHECK(removed == 2 && nt_count(t, NODE_INVERT) == 0 && nt_count(t, NODE_VALUE) == 0 && nt_count(t, NODE_TEX_IMAGE) == 1,
          "Alt+X: os nodes sem uso saem (%d)", removed);
    // Link Active to Selected, factors, labels, reset.
    int m1 = nodetree_add_node(t, NODE_MIX_SHADER, 0, 500), m2 = nodetree_add_node(t, NODE_MIX_SHADER, 0, 700);
    nt_select(t, 0, m1);
    t->nodes[m2].selected = true;
    t->active = 0;
    CHECK(nw_link_active_to_selected(t, false) == 2 && nt_linked(t, 0, 0, m1, 1) && nt_linked(t, 0, 0, m2, 1), "K: ativo ligado aos selecionados");
    nt_select(t, m1, m2);
    nw_change_factor(t, 0.1f, false, 0);
    CHECK(fabsf(t->nodes[m1].in[0][0] - 0.6f) < 1e-6f, "Alt+->: fator +0,1");
    nw_change_factor(t, 0, true, 1.0f);
    nw_change_factor(t, 0.1f, false, 0);
    CHECK(t->nodes[m2].in[0][0] == 1.0f, "fator preso em 1");
    snprintf(t->nodes[m1].label, sizeof t->nodes[m1].label, "x");
    CHECK(nw_clear_labels(t) == 1 && !t->nodes[m1].label[0], "Alt+L: rótulo limpo");
    CHECK(nw_reset_nodes(t) == 2 && t->nodes[m1].in[0][0] == 0.5f && nt_linked(t, 0, 0, m1, 1), "Backspace: valores padrão, ligações ficam");
    free(t);
}

static void test_nodes_search(void) {
    printf("\n[nodes: busca, histórico e sugestões]\n");
    char list[1024] = "";
    node_recent_push(list, sizeof list, NODE_MIX);
    node_recent_push(list, sizeof list, NODE_MATH);
    node_recent_push(list, sizeof list, NODE_MIX);
    CHECK(strcmp(list, "ShaderNodeMix ShaderNodeMath") == 0, "o mais recente primeiro, sem repetir (%s)", list);
    CHECK(node_recent_rank(list, NODE_MATH) == 1 && node_recent_rank(list, NODE_VALUE) == -1, "posição no histórico");
    const NodeDef* defs[NODE_TYPE_COUNT];
    int nd = node_def_list(defs, NODE_TYPE_COUNT);
    for (int i = 0; i < nd; i++) node_recent_push(list, sizeof list, defs[i]->type);
    int types[64];
    CHECK(node_recent_types(list, types, 64) == NODE_RECENT_MAX && types[0] == defs[nd - 1]->type, "guarda os %d últimos", NODE_RECENT_MAX);
    CHECK(node_recent_types("ShaderNodeNada ShaderNodeMath", types, 64) == 1 && types[0] == NODE_MATH, "idnames desconhecidos ignorados");

    // Nothing dragged: the 6 most recent.
    snprintf(list, sizeof list, "ShaderNodeMix ShaderNodeMath ShaderNodeEmission ShaderNodeTexNoise ShaderNodeValue "
                                "ShaderNodeInvert ShaderNodeGamma");
    NodeSuggestion sug[NODE_SUGGESTIONS];
    int n = node_search_suggest(list, -1, false, NULL, sug, NODE_SUGGESTIONS);
    CHECK(n == 6 && sug[0].type == NODE_MIX && sug[5].type == NODE_INVERT && sug[0].recent, "sem fio: os 6 recentes");
    // A color dragged from an output: 3 recent nodes that take it, then the best exact color inputs (Principled first).
    n = node_search_suggest(list, SOCK_COLOR, true, "Color", sug, NODE_SUGGESTIONS);
    CHECK(n == 6 && sug[0].type == NODE_MIX && sug[1].type == NODE_MATH && sug[2].type == NODE_EMISSION && sug[2].recent,
          "fio de cor: 3 recentes que aceitam");
    CHECK(!sug[3].recent && sug[3].type == NODE_BSDF_PRINCIPLED && sug[3].sock == nw_input(NODE_BSDF_PRINCIPLED, "Base Color"),
          "depois o melhor encaixe exato: Cor base do Principled");
    bool exact = true;
    for (int k = 3; k < 6; k++) {
        const NodeDef* d = node_def(sug[k].type);
        exact = exact && d->in[sug[k].sock].type == SOCK_COLOR;
        for (int j = 0; j < 3; j++) exact = exact && sug[k].type != sug[j].type;
    }
    CHECK(exact, "os 3 de encaixe são entradas de cor, sem repetir os recentes");
    CHECK(sug[0].sock == nw_input(NODE_MIX, "A_Color") && sug[2].sock == nw_input(NODE_EMISSION, "Color"),
          "o recente liga na entrada certa (Mix: A da cor)");
    // A shader: only shader inputs (the recent Math can't take it).
    n = node_search_suggest(list, SOCK_SHADER, true, "BSDF", sug, NODE_SUGGESTIONS);
    bool shaders = n >= 3;
    for (int k = 0; k < n; k++) shaders = shaders && node_def(sug[k].type)->in[sug[k].sock].type == SOCK_SHADER;
    CHECK(shaders && sug[0].type == NODE_MIX_SHADER && !sug[0].recent, "fio de shader: só entradas de shader (%d)", n);
    // From an input (Base Color) towards an output: Image Texture's Color first.
    n = node_search_suggest("", SOCK_COLOR, false, "Base Color", sug, NODE_SUGGESTIONS);
    CHECK(n == 6 && sug[0].type == NODE_TEX_IMAGE && sug[0].sock == 0, "de uma entrada de cor: a Cor da imagem primeiro");
    // userpref.ini keeps the history.
    Prefs p, q;
    prefs_default(&p);
    snprintf(p.node_recent, sizeof p.node_recent, "%s", list);
    char path[512];
    snprintf(path, sizeof path, "tlender_test_nodes_prefs.ini");
    bool ok = prefs_save(&p, path);
    prefs_default(&q);
    ok = ok && prefs_load(&q, path);
    tl_remove_file(path);
    CHECK(ok && strcmp(q.node_recent, list) == 0, "histórico salvo e lido do userpref.ini");
    // Keymap: the node editor's shortcuts are Blender's / Node Wrangler's and conflict with nothing.
    Keymap km;
    keymap_default(&km);
    char sc[64];
    keymap_format_chord(km.chord[KM_NW_TEXTURE_SETUP][0], sc, sizeof sc);
    CHECK(strcmp(sc, "Ctrl+T") == 0, "Ctrl+T: textura com mapeamento");
    keymap_format_chord(km.chord[KM_NW_MERGE_MIX][1], sc, sizeof sc);
    CHECK(strcmp(sc, "Ctrl+0") == 0, "Ctrl+0: juntar");
    bool free_ = true;
    for (int a = 0; a < KM_ACTION_COUNT; a++)
        for (int s = 0; s < KM_SLOTS; s++)
            if (keymap_action_context((KmAction)a) == KMC_NODE && keymap_conflict(&km, (KmAction)a, s, NULL) >= 0) free_ = false;
    CHECK(free_, "atalhos do editor de shader sem conflito");
}

// --- Organizing the nodes (node_layout.h): the automatic layout and the keys that tidy the selection -------------------

static void nl_sizes(const NodeTree* t, NodeLayoutSizes* s) {
    memset(s, 0, sizeof *s);
    for (int i = 0; i < t->node_count; i++) {
        const NodeDef* d = node_def(t->nodes[i].type);
        s->w[i] = d->width;
        s->h[i] = 50.0f + 22.0f * (float)(d->nin + d->nout);
    }
}

static void test_nodes_layout(void) {
    printf("\n[nodes: organizar o gráfico e os selecionados]\n");
    static NodeLayoutSizes s;
    NodeTree* t = nt_new(); // 0 Principled -> 1 Output
    int base = nw_input(NODE_BSDF_PRINCIPLED, "Base Color"), rough = nw_input(NODE_BSDF_PRINCIPLED, "Roughness");
    // a texture chain and a value, thrown on top of each other: Coordinates -> Noise -> Ramp -> Base Color; Value -> Roughness
    int coord = nodetree_add_node(t, NODE_TEX_COORD, 0, 0), noise = nodetree_add_node(t, NODE_TEX_NOISE, 10, 10);
    int ramp = nodetree_add_node(t, NODE_COLOR_RAMP, 20, 20), val = nodetree_add_node(t, NODE_VALUE, 30, 30);
    int lonely = nodetree_add_node(t, NODE_TEX_CHECKER, 40, 40); // no link
    nodetree_link(t, coord, 0, noise, 0);
    nodetree_link(t, noise, 0, ramp, 0);
    nodetree_link(t, ramp, 0, 0, base);
    nodetree_link(t, val, 0, 0, rough);
    t->nodes[0].x = t->nodes[1].x = 25; // the Principled and the Output in the pile too
    t->nodes[0].y = t->nodes[1].y = 25;
    nl_sizes(t, &s);
    CHECK(node_layout_overlaps(t, &s, NULL), "antes: nodes uns sobre os outros");
    float x0 = 1e9f, y0 = 1e9f;
    for (int i = 0; i < t->node_count; i++) x0 = fminf(x0, t->nodes[i].x), y0 = fminf(y0, t->nodes[i].y);
    int n = node_layout_arrange(t, &s, false);
    CHECK(n == t->node_count, "organizou os %d nodes (%d)", t->node_count, n);
    CHECK(!node_layout_overlaps(t, &s, NULL), "depois: nenhum node sobre outro");
    CHECK(node_layout_crossings(t, &s) == 0, "nenhuma ligação cruzando (%d)", node_layout_crossings(t, &s));
    // columns by the links: each node left of the one it feeds, with a gap
    bool left_to_right = true;
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* k = &t->links[l];
        left_to_right &= t->nodes[k->from].x + s.w[k->from] + 20.0f <= t->nodes[k->to].x;
    }
    CHECK(left_to_right, "cada node à esquerda do node que alimenta");
    CHECK(t->nodes[1].x > t->nodes[0].x && t->nodes[0].x > t->nodes[ramp].x && t->nodes[ramp].x > t->nodes[noise].x &&
              t->nodes[noise].x > t->nodes[coord].x,
          "a cadeia em colunas: Coordenadas | Noise | Rampa | Principled | Saída");
    CHECK(fabsf(t->nodes[val].x + s.w[val] - (t->nodes[ramp].x + s.w[ramp])) < 0.5f,
          "o Valor na coluna da Rampa (perto do node que alimenta), encostado à direita da coluna");
    CHECK(t->nodes[val].y > t->nodes[ramp].y, "Valor (Rugosidade) abaixo da Rampa (Cor base), na ordem dos sockets");
    float bottom = -1e9f;
    for (int i = 0; i < t->node_count; i++)
        if (i != lonely) bottom = fmaxf(bottom, t->nodes[i].y + s.h[i]);
    CHECK(t->nodes[lonely].y > bottom, "o node sem ligação numa fileira embaixo do gráfico");
    float nx0 = 1e9f, ny0 = 1e9f;
    for (int i = 0; i < t->node_count; i++) nx0 = fminf(nx0, t->nodes[i].x), ny0 = fminf(ny0, t->nodes[i].y);
    CHECK(fabsf(nx0 - x0) < 1.0f && fabsf(ny0 - y0) < 1.0f, "o canto do gráfico fica no lugar (%.0f, %.0f)", nx0, ny0);
    // again: nothing moves (stable)
    float keep[NT_MAX_NODES][2];
    for (int i = 0; i < t->node_count; i++) keep[i][0] = t->nodes[i].x, keep[i][1] = t->nodes[i].y;
    int again = node_layout_arrange(t, &s, false);
    bool same = true;
    for (int i = 0; i < t->node_count; i++) same &= fabsf(keep[i][0] - t->nodes[i].x) < 0.5f && fabsf(keep[i][1] - t->nodes[i].y) < 0.5f;
    CHECK(again == 0 && same, "organizar de novo não muda nada");
    // the selected only: the others stay where they are
    t->nodes[coord].x += 300.0f;
    t->nodes[noise].y += 500.0f;
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = i == coord || i == noise;
    float px = t->nodes[0].x, py = t->nodes[0].y;
    node_layout_arrange(t, &s, true);
    CHECK(t->nodes[0].x == px && t->nodes[0].y == py, "só os selecionados: o Principled não se move");
    CHECK(t->nodes[coord].x + s.w[coord] < t->nodes[noise].x, "só os selecionados: Coordenadas à esquerda do Noise de novo");
    // crossings undone: two chains feeding two inputs in the opposite order
    NodeTree* c = nt_new();
    int m = nodetree_add_node(c, NODE_MIX_SHADER, -300, 0);
    int e1 = nodetree_add_node(c, NODE_EMISSION, -600, 400), e2 = nodetree_add_node(c, NODE_BSDF_DIFFUSE, -600, -400);
    int v1 = nodetree_add_node(c, NODE_VALUE, -900, -400), v2 = nodetree_add_node(c, NODE_VALUE, -900, 400);
    nodetree_link(c, e1, 0, m, 1);
    nodetree_link(c, e2, 0, m, 2);
    nodetree_link(c, v1, 0, e1, 1); // Emission strength
    nodetree_link(c, v2, 0, e2, 1);
    nodetree_link(c, m, 0, 1, 0);
    nl_sizes(c, &s);
    int before = node_layout_crossings(c, &s);
    node_layout_arrange(c, &s, false);
    CHECK(before > 0 && node_layout_crossings(c, &s) == 0 && !node_layout_overlaps(c, &s, NULL),
          "cruzamentos desfeitos (%d -> %d), sem sobrepor", before, node_layout_crossings(c, &s));
    CHECK(c->nodes[e1].y < c->nodes[e2].y, "o shader da 1ª entrada do Mix acima do da 2ª");
    free(c);
    // tidying the selection
    NodeTree* r = nt_new();
    int a = nodetree_add_node(r, NODE_VALUE, 0, 0), b = nodetree_add_node(r, NODE_VALUE, 50, 300), d = nodetree_add_node(r, NODE_VALUE, 400, 120);
    nl_sizes(r, &s);
    for (int i = 0; i < r->node_count; i++) r->nodes[i].selected = i == a || i == b || i == d;
    r->active = a;
    CHECK(node_layout_tidy(r, &s, NODE_TIDY_ROW) > 0 && r->nodes[b].y == r->nodes[a].y && r->nodes[d].y == r->nodes[a].y,
          "alinhar em linha: a mesma altura do ativo");
    CHECK(!node_layout_overlaps(r, &s, (bool[NT_MAX_NODES]){ [2] = true, [3] = true, [4] = true }), "em linha sem um sobre o outro");
    node_layout_tidy(r, &s, NODE_TIDY_COLUMN);
    CHECK(r->nodes[b].x == r->nodes[a].x && r->nodes[d].x == r->nodes[a].x, "alinhar em coluna: a mesma borda esquerda");
    CHECK(!node_layout_overlaps(r, &s, (bool[NT_MAX_NODES]){ [2] = true, [3] = true, [4] = true }), "em coluna sem um sobre o outro");
    r->nodes[a].y = 0, r->nodes[b].y = 100, r->nodes[d].y = 600;
    node_layout_tidy(r, &s, NODE_TIDY_DISTRIBUTE_Y);
    float g1 = r->nodes[b].y - (r->nodes[a].y + s.h[a]), g2 = r->nodes[d].y - (r->nodes[b].y + s.h[b]);
    CHECK(fabsf(g1 - g2) < 0.5f && r->nodes[a].y == 0 && r->nodes[d].y == 600, "distribuir na vertical: o mesmo espaço, as pontas ficam");
    r->nodes[a].x = 0, r->nodes[b].x = 30, r->nodes[d].x = 900;
    r->nodes[a].y = r->nodes[b].y = r->nodes[d].y = 0;
    node_layout_tidy(r, &s, NODE_TIDY_DISTRIBUTE_X);
    g1 = r->nodes[b].x - (r->nodes[a].x + s.w[a]);
    g2 = r->nodes[d].x - (r->nodes[b].x + s.w[b]);
    CHECK(fabsf(g1 - g2) < 0.5f && r->nodes[d].x == 900, "distribuir na horizontal: o mesmo espaço");
    node_layout_tidy(r, &s, NODE_TIDY_STACK);
    CHECK(fabsf(r->nodes[b].x - (r->nodes[a].x + s.w[a] + 20.0f)) < 0.5f && fabsf(r->nodes[d].x - (r->nodes[b].x + s.w[b] + 20.0f)) < 0.5f,
          "encostar: um logo depois do outro");
    for (int i = 0; i < r->node_count; i++) r->nodes[i].selected = i == a;
    CHECK(node_layout_tidy(r, &s, NODE_TIDY_ROW) == 0, "um node só: nada a alinhar");
    free(r);
    // the other node editors run the same code: a geometry nodes and a compositor node, unlinked, in a row
    NodeTree* g = malloc(sizeof *g);
    nodetree_init(g);
    int gi = nodetree_add_node(g, GEO_NODE_FIRST, 0, 0), gj = nodetree_add_node(g, GEO_NODE_FIRST, 0, 0);
    int ci = nodetree_add_node(g, CMP_NODE_FIRST, 0, 0);
    nl_sizes(g, &s);
    CHECK(gi >= 0 && gj >= 0 && ci >= 0 && node_layout_arrange(g, &s, false) == 3 && !node_layout_overlaps(g, &s, NULL),
          "geometria e composição: lado a lado, sem sobrepor");
    free(g);
    // the keys: free in the node editor and in the window
    Keymap km;
    keymap_default(&km);
    const int keys[] = { KM_NODE_ARRANGE_ALL, KM_NODE_ARRANGE_SELECTED, KM_NODE_ALIGN_ROW, KM_NODE_ALIGN_COLUMN,
                         KM_NODE_DISTRIBUTE_X, KM_NODE_DISTRIBUTE_Y, KM_NODE_STACK };
    bool free_keys = true;
    for (size_t k = 0; k < sizeof keys / sizeof keys[0]; k++)
        free_keys &= km.chord[keys[k]][0].key != 0 && keymap_conflict(&km, (KmAction)keys[k], 0, NULL) < 0;
    CHECK(free_keys, "as 7 teclas de organizar sem conflito");
    free(t);
}

static void test_nodes_all(void) {
    test_nodes_ramp();
    test_nodes_texture_setup();
    test_nodes_principled_setup();
    test_nodes_merge_swap();
    test_nodes_lazy_preview();
    test_nodes_search();
    test_nodes_layout();
}

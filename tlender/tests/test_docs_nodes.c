// The manual's node reference (docs_nodes.c): every node type of every node tree has its text in the three languages
// (description, every input, output and property, an example that builds), and search finds nodes. Included by
// test_docs.c.
#include "comp_nodes.h"
#include "docs_nodes.h"
#include "node_preview.h"

static void test_docs_nodes_parser(void) {
    const char* text = "\xEF\xBB\xBF# comentário\r\n"
                       "@node *\n"
                       "in Normal: comum.\n"
                       "@node ShaderNodeTexNoise\n"
                       "@tags perlin\n"
                       "Linha um\n"
                       "linha dois.\n"
                       "in Scale: a escala.\n"
                       "out Fac: o ruído: em cinza.\n"
                       "prop Normalizar: normaliza.\n"
                       "- dica\n"
                       "> nota\n"
                       "> segue\n"
                       "@example ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Base Color\n";
    DocNodes d;
    bool ok = docs_nodes_parse(&d, text);
    CHECK(ok && d.entry_count == 2 && d.common == 0, "texto de nodes de teste: 2 entradas, a comum primeiro (%s)", d.error);
    int e = docs_nodes_find(&d, "ShaderNodeTexNoise");
    CHECK(e == 1 && !strcmp(d.entries[1].tags, "perlin") && !strcmp(d.entries[1].example,
                                                                     "ShaderNodeTexNoise:Fac > ShaderNodeBsdfPrincipled:Base Color"),
          "tags e exemplo");
    if (e == 1) {
        const DocNodeEntry* en = &d.entries[1];
        CHECK(en->line_count == 6, "linhas da entrada: %d", en->line_count);
        if (en->line_count == 6) {
            const DocNodeLine* l = &d.lines[en->first_line];
            CHECK(l[0].type == DNL_PARA && !strcmp(l[0].text, "Linha um linha dois."), "parágrafo junta as linhas");
            CHECK(l[1].type == DNL_IN && !strcmp(l[1].key, "Scale") && !strcmp(l[1].text, "a escala."), "in");
            CHECK(l[2].type == DNL_OUT && !strcmp(l[2].key, "Fac") && !strcmp(l[2].text, "o ruído: em cinza."),
                  "out (dois-pontos no texto ficam)");
            CHECK(l[3].type == DNL_PROP && !strcmp(l[3].key, "Normalizar"), "prop");
            CHECK(l[4].type == DNL_TIP && l[5].type == DNL_NOTE && !strcmp(l[5].text, "nota segue"), "dica e nota contínua");
        }
        DocNodeView v;
        CHECK(docs_node_view("ShaderNodeTexNoise", &v), "view do Ruído");
        int scale = -1, normal = -1;
        for (int i = 0; i < v.nin; i++) {
            if (!strcmp(v.in[i].name, "Scale")) scale = i;
        }
        const char* t = scale >= 0 ? docs_node_socket_text(&d, e, &v, DNL_IN, scale) : NULL;
        CHECK(t && !strcmp(t, "a escala."), "texto do socket pelo nome do Blender");
        // The Principled's Normal takes the common line.
        DocNodeView p;
        docs_node_view("ShaderNodeBsdfPrincipled", &p);
        for (int i = 0; i < p.nin; i++)
            if (!strcmp(p.in[i].name, "Normal")) normal = i;
        t = normal >= 0 ? docs_node_socket_text(&d, -1, &p, DNL_IN, normal) : NULL;
        CHECK(t && !strcmp(t, "comum."), "socket sem linha própria usa a linha comum");
    }
    docs_nodes_free(&d);
    CHECK(!docs_nodes_parse(&d, "texto solto\n") && d.error[0], "texto antes do primeiro @node é erro");
    docs_nodes_free(&d);
    CHECK(!docs_nodes_parse(&d, "@node A\nin sem dois pontos\n") && d.error[0], "in sem ': ' é erro");
    docs_nodes_free(&d);
    CHECK(!docs_nodes_parse(&d, "@node A\n@node A\n") && d.error[0], "@node repetido é erro");
    docs_nodes_free(&d);
}

// Every line key of an entry names a socket or a property of its node.
static bool line_resolves(const DocNodeLine* ln, const DocNodeView* v) {
    if (ln->type == DNL_PROP) {
        for (int i = 0; i < v->nprops; i++)
            if (!strcmp(ln->key, v->props[i].label)) return true;
        return false;
    }
    const DocNodeSocket* s = ln->type == DNL_IN ? v->in : v->out;
    int n = ln->type == DNL_IN ? v->nin : v->nout;
    for (int i = 0; i < n; i++)
        if ((s[i].name && !strcmp(ln->key, s[i].name)) || (s[i].ident && !strcmp(ln->key, s[i].ident)) ||
            (s[i].label && !strcmp(ln->key, s[i].label)))
            return true;
    return false;
}

static void test_docs_nodes_coverage(void) {
    static const char* const langs[LANG_COUNT] = { "pt", "en", "es" };
    int families = docs_node_family_count();
    CHECK(families >= 4, "famílias de nodes: %d (Shader, Mundo, Compositor, AnimGraph)", families);
    DocNodeView* v = malloc(sizeof *v);
    if (!v) return;
    int total = 0;
    for (int f = 0; f < families; f++) {
        const DocNodeFamily* fam = docs_node_family(f);
        int n = fam->count();
        CHECK(n > 0, "família %s tem nodes (%d)", fam->id, n);
        total += n;
    }
    // Shader material nodes, world-only nodes and the compositor's own: every one is listed.
    CHECK(docs_node_family_of("ShaderNodeBsdfPrincipled") == 0 && docs_node_family_of("ShaderNodeBackground") == 1 &&
              docs_node_family_of("CompositorNodeGlare") == 2 && docs_node_family_of("AnimGraph.StateMachine") == 3,
          "cada node na família do seu editor");
    for (int lang = 0; lang < LANG_COUNT; lang++) {
        const DocNodes* d = docs_nodes_get(lang);
        CHECK(d->error[0] == '\0' && d->entry_count > 100, "docs/nodes_%s.md lido: %d entradas %s", langs[lang], d->entry_count,
              d->error);
        int missing = 0, no_para = 0, no_socket = 0, bad_lines = 0, bad_examples = 0, no_self = 0, bad_links = 0;
        char first_missing[256] = "", first_socket[256] = "", first_bad[256] = "", first_ex[400] = "";
        for (int f = 0; f < families; f++) {
            const DocNodeFamily* fam = docs_node_family(f);
            int n = fam->count();
            for (int i = 0; i < n; i++) {
                if (!fam->get(i, v)) continue;
                int e = docs_nodes_find(d, v->key);
                if (e < 0) {
                    if (!missing++) snprintf(first_missing, sizeof first_missing, "%s", v->key);
                    continue;
                }
                if (!docs_node_summary(d, e)[0]) no_para++;
                for (int t = DNL_IN; t <= DNL_PROP; t++) {
                    int c = t == DNL_IN ? v->nin : t == DNL_OUT ? v->nout : v->nprops;
                    for (int k = 0; k < c; k++)
                        if (!docs_node_socket_text(d, e, v, t, k)) {
                            if (!no_socket++)
                                snprintf(first_socket, sizeof first_socket, "%s %s %s", v->key,
                                         t == DNL_IN ? "in" : t == DNL_OUT ? "out" : "prop",
                                         t == DNL_PROP ? v->props[k].label : (t == DNL_IN ? v->in[k].label : v->out[k].label));
                        }
                }
                const DocNodeEntry* en = &d->entries[e];
                for (int l = en->first_line; l < en->first_line + en->line_count; l++) {
                    const DocNodeLine* ln = &d->lines[l];
                    if (ln->type < DNL_IN) continue;
                    if (!line_resolves(ln, v) && !bad_lines++)
                        snprintf(first_bad, sizeof first_bad, "%s: %s", v->key, ln->key);
                }
                // The example: parses, has the node, and (node trees) builds with every link.
                DocExample ex;
                if (!docs_example_parse(en->example, &ex)) {
                    if (!bad_examples++) snprintf(first_ex, sizeof first_ex, "%s: %s", v->key, ex.error);
                    continue;
                }
                bool self = false;
                for (int k = 0; k < ex.node_count; k++) {
                    char base[DOCN_KEY_LEN];
                    snprintf(base, sizeof base, "%s", ex.nodes[k].key);
                    char* h = strchr(base, '#');
                    if (h) *h = '\0';
                    self |= !strcmp(base, v->key);
                }
                if (!self) no_self++;
                for (int l = 0; l < ex.link_count; l++)
                    if (ex.nodes[ex.links[l].to].column <= ex.nodes[ex.links[l].from].column) bad_links++;
                if (v->tree_kind != DOCN_TREE_OTHER && lang == 0) {
                    NodeTree* t = malloc(sizeof *t);
                    if (!t) continue;
                    nodetree_init(t);
                    int idx[DOCN_EX_MAX_NODES];
                    for (int k = 0; k < ex.node_count; k++) {
                        char base[DOCN_KEY_LEN];
                        snprintf(base, sizeof base, "%s", ex.nodes[k].key);
                        char* h = strchr(base, '#');
                        if (h) *h = '\0';
                        const NodeDef* nd = node_def_by_idname(base);
                        idx[k] = nd ? nodetree_add_node(t, nd->type, 0, 0) : -1;
                    }
                    for (int l = 0; l < ex.link_count; l++) {
                        const DocExampleLink* k = &ex.links[l];
                        if (idx[k->from] < 0 || idx[k->to] < 0 || !nodetree_link(t, idx[k->from], k->from_sock, idx[k->to], k->to_sock)) {
                            if (!bad_links++) snprintf(first_ex, sizeof first_ex, "%s: ligação %d recusada", v->key, l);
                        }
                    }
                    free(t);
                }
            }
        }
        CHECK(missing == 0, "%s: todo node tem texto (%d sem; o 1º: %s)", langs[lang], missing, first_missing);
        CHECK(no_para == 0, "%s: toda entrada tem um parágrafo (%d sem)", langs[lang], no_para);
        CHECK(no_socket == 0, "%s: toda entrada, saída e propriedade tem explicação (%d sem; a 1ª: %s)", langs[lang], no_socket,
              first_socket);
        CHECK(bad_lines == 0, "%s: toda linha in/out/prop nomeia um socket do node (%d não; a 1ª: %s)", langs[lang], bad_lines,
              first_bad);
        CHECK(bad_examples == 0 && no_self == 0 && bad_links == 0, "%s: todo exemplo é lido, tem o próprio node e liga (%d, %d, %d; %s)",
              langs[lang], bad_examples, no_self, bad_links, first_ex);
        // No entry for a node that doesn't exist (a renamed idname).
        int stale = 0;
        char first_stale[96] = "";
        for (int e = 0; e < d->entry_count; e++) {
            if (e == d->common) continue;
            if (!docs_node_view(d->entries[e].key, v) && !stale++)
                snprintf(first_stale, sizeof first_stale, "%s", d->entries[e].key);
        }
        CHECK(stale == 0, "%s: nenhuma entrada de node que não existe (%d; %s)", langs[lang], stale, first_stale);
    }
    // The three languages explain the same sockets (the same in/out/prop keys per node) and have the same examples.
    const DocNodes* pt = docs_nodes_get(LANG_PT_BR);
    int diff = 0;
    char first_diff[160] = "";
    for (int lang = 1; lang < LANG_COUNT; lang++) {
        const DocNodes* d = docs_nodes_get(lang);
        for (int e = 0; e < pt->entry_count; e++) {
            int o = docs_nodes_find(d, pt->entries[e].key);
            if (o < 0) continue;
            const DocNodeEntry *a = &pt->entries[e], *b = &d->entries[o];
            bool same = !strcmp(a->example, b->example);
            int ka = 0, kb = 0;
            for (int l = a->first_line; l < a->first_line + a->line_count; l++) ka += pt->lines[l].type >= DNL_IN;
            for (int l = b->first_line; l < b->first_line + b->line_count; l++) kb += d->lines[l].type >= DNL_IN;
            same &= ka == kb;
            if (!same && !diff++) snprintf(first_diff, sizeof first_diff, "%s (%s)", a->key, langs[lang]);
        }
    }
    CHECK(diff == 0, "as 3 línguas têm os mesmos exemplos e sockets explicados (%d diferentes; %s)", diff, first_diff);
    CHECK(total > 150, "nodes na referência: %d", total);
    free(v);
}

static void test_docs_nodes_examples(void) {
    DocExample ex;
    bool ok = docs_example_parse("ShaderNodeTexCoord:UV > ShaderNodeMapping:Vector; ShaderNodeMapping:Vector > ShaderNodeTexImage:Vector; "
                                 "ShaderNodeTexImage:Color > ShaderNodeBsdfPrincipled:Base Color; "
                                 "ShaderNodeBsdfPrincipled:0 > ShaderNodeOutputMaterial:Surface",
                                 &ex);
    CHECK(ok && ex.node_count == 5 && ex.link_count == 4 && ex.columns == 5, "exemplo em cadeia: 5 nodes em 5 colunas (%s)", ex.error);
    if (ok) {
        CHECK(ex.nodes[0].column == 0 && ex.nodes[4].column == 4, "colunas pela profundidade");
        CHECK(ex.links[3].from_sock == 0, "socket pelo índice");
    }
    ok = docs_example_parse("AnimGraph.Clip:Pose > AnimGraph.Blend:A; AnimGraph.Clip#2:Pose > AnimGraph.Blend:B; "
                            "AnimGraph.Blend:Pose > AnimGraph.Output:Pose",
                            &ex);
    CHECK(ok && ex.node_count == 4 && ex.nodes[0].row != ex.nodes[2].row && ex.nodes[0].column == ex.nodes[2].column, "dois nodes do mesmo tipo (#2) em linhas diferentes");
    CHECK(!docs_example_parse("ShaderNodeTexNoise:Nada > ShaderNodeBsdfPrincipled:Base Color", &ex) && ex.error[0],
          "socket desconhecido é erro");
    CHECK(!docs_example_parse("ShaderNodeNada:Fac > ShaderNodeBsdfPrincipled:Base Color", &ex), "node desconhecido é erro");
    CHECK(!docs_example_parse("", &ex), "exemplo vazio é erro");
}

// The previews of the reference: the documented shader / texture node of an example renders something.
static void test_docs_nodes_previews(void) {
    const DocNodes* d = docs_nodes_get(LANG_PT_BR);
    static const char* const keys[] = { "ShaderNodeTexNoise", "ShaderNodeBsdfPrincipled", "ShaderNodeTexChecker",
                                        "ShaderNodeBackground", "ShaderNodeVolumePrincipled" };
    for (int k = 0; k < (int)(sizeof keys / sizeof keys[0]); k++) {
        int e = docs_nodes_find(d, keys[k]);
        DocExample ex;
        if (e < 0 || !docs_example_parse(d->entries[e].example, &ex)) {
            CHECK(false, "exemplo de %s", keys[k]);
            continue;
        }
        NodeTree* t = malloc(sizeof *t);
        uint8_t* rgba = malloc(48 * 48 * 4);
        if (!t || !rgba) {
            free(t);
            free(rgba);
            return;
        }
        nodetree_init(t);
        int idx[DOCN_EX_MAX_NODES], self = -1;
        for (int i = 0; i < ex.node_count; i++) {
            idx[i] = nodetree_add_node(t, node_def_by_idname(ex.nodes[i].key)->type, 0, 0);
            if (!strcmp(ex.nodes[i].key, keys[k])) self = idx[i];
        }
        for (int l = 0; l < ex.link_count; l++)
            nodetree_link(t, idx[ex.links[l].from], ex.links[l].from_sock, idx[ex.links[l].to], ex.links[l].to_sock);
        bool rendered = self >= 0 && node_preview_render(t, self, NODE_PREVIEW_SPHERE, 48, rgba);
        int lo = 255, hi = 0;
        for (int p = 0; rendered && p < 48 * 48; p++) {
            int g = rgba[p * 4 + 1];
            lo = g < lo ? g : lo;
            hi = g > hi ? g : hi;
        }
        CHECK(rendered && hi > lo + 8, "prévia do exemplo de %s renderiza (verde %d..%d)", keys[k], lo, hi);
        free(t);
        free(rgba);
    }
}

static void test_docs_nodes_search(void) {
    DocNodeHit hits[32];
    int n = docs_node_search(LANG_PT_BR, "ruido", hits, 32);
    bool noise = false;
    for (int i = 0; i < n; i++) noise |= !strcmp(hits[i].key, "ShaderNodeTexNoise");
    CHECK(noise, "buscar \"ruido\" acha a Textura de ruído (%d resultados)", n);
    n = docs_node_search(LANG_PT_BR, "glare", hits, 32);
    CHECK(n > 0 && !strcmp(hits[0].key, "CompositorNodeGlare"), "buscar \"glare\" acha o Brilho do compositor primeiro");
    n = docs_node_search(LANG_PT_BR, "maquina de estados", hits, 32);
    CHECK(n > 0 && !strcmp(hits[0].key, "AnimGraph.StateMachine"), "buscar \"maquina de estados\" acha o node do AnimGraph");
    n = docs_node_search(LANG_PT_BR, "matematica", hits, 32);
    int math = 0;
    for (int i = 0; i < n; i++) math += !strcmp(hits[i].key, "ShaderNodeMath");
    CHECK(math == 1, "um node em várias famílias aparece uma vez (Matemática: %d)", math);
    CHECK(docs_node_search(LANG_PT_BR, "xyzzyplugh", hits, 32) == 0, "busca de nodes sem resultado");
}

// Another node editor registers its family: its nodes join the reference.
static int fake_count(void) { return 1; }
static bool fake_get(int i, DocNodeView* v) {
    if (i != 0) return false;
    memset(v, 0, sizeof *v);
    snprintf(v->key, sizeof v->key, "%s", "TesteNodeFalso");
    v->label = "Falso";
    v->category = "Teste";
    v->tree_kind = DOCN_TREE_OTHER;
    return true;
}

static void test_docs_nodes_family_register(void) {
    DocNodeFamily f = { "teste", "Teste", fake_count, fake_get };
    int before = docs_node_family_count();
    CHECK(docs_node_family_register(&f) && docs_node_family_count() == before + 1, "família nova registrada");
    CHECK(!docs_node_family_register(&f), "a mesma família não entra duas vezes");
    DocNodeView v;
    CHECK(docs_node_view("TesteNodeFalso", &v) && docs_node_family_of("TesteNodeFalso") == before, "node da família nova encontrado");
    CHECK(docs_node_family_unregister("teste") && docs_node_family_count() == before, "família tirada");
}

static void test_docs_nodes_all(void) {
    test_docs_nodes_parser();
    test_docs_nodes_coverage();
    test_docs_nodes_examples();
    test_docs_nodes_previews();
    test_docs_nodes_search();
    test_docs_nodes_family_register();
}

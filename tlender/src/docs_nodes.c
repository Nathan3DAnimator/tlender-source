#include "docs_nodes.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animgraph.h"
#include "comp_nodes.h"
#include "crowd.h"
#include "docs.h"
#include "i18n.h"
#include "nodes.h"
#include "simnodes.h"
#include "geonodes.h"
#include "world.h"

// The node texts, embedded by the build (tools/embed_text.cmake), NUL-terminated.
static const unsigned char k_nodes_pt[] = {
#include "nodes_pt.md.inc"
};
static const unsigned char k_nodes_en[] = {
#include "nodes_en.md.inc"
};
static const unsigned char k_nodes_es[] = {
#include "nodes_es.md.inc"
};

const char* docs_nodes_source(int lang) {
    switch (lang) {
    case LANG_EN: return (const char*)k_nodes_en;
    case LANG_ES: return (const char*)k_nodes_es;
    default: return (const char*)k_nodes_pt;
    }
}

// --- Families ----------------------------------------------------------------------------------------------------

static void fmt_num(char* out, size_t cap, float v) {
    if (fabsf(v) >= 1e8f) snprintf(out, cap, "%s", v < 0 ? "-inf" : "inf");
    else snprintf(out, cap, "%.4g", v);
}

// A socket of the shader / compositor tables as the reference shows it.
static void socket_from_def(DocNodeSocket* o, const SocketDef* s, bool input) {
    memset(o, 0, sizeof *o);
    o->name = s->name;
    o->ident = s->ident;
    o->label = s->label;
    o->panel = s->panel;
    o->linkable = !input || socket_linkable(s);
    o->color = o->linkable ? node_socket_type_color(s->type) : 0;
    if (!input || s->type == SOCK_SHADER || (s->flags & SOCKF_HIDE_VALUE)) return;
    char a[24], b[24], c[24];
    if (s->flags & SOCKF_MENU) {
        int i = cmp_menu_index(s, (int)lroundf(s->def[0]));
        if (i >= 0 && s->items) o->def_msgid = s->items[i];
        o->items = s->items;
        o->nitems = s->nitems;
    } else if (s->flags & SOCKF_BOOL) {
        o->def_msgid = s->def[0] != 0.0f ? N_("Ligado") : N_("Desligado");
    } else if (s->flags & SOCKF_INT) {
        snprintf(o->def, sizeof o->def, "%d", (int)lroundf(s->def[0]));
    } else if (s->type == SOCK_VECTOR) {
        float k = (s->flags & SOCKF_ANGLE) ? 57.29578f : 1.0f;
        fmt_num(a, sizeof a, s->def[0] * k);
        fmt_num(b, sizeof b, s->def[1] * k);
        fmt_num(c, sizeof c, s->def[2] * k);
        if (s->flags & SOCKF_VEC2) snprintf(o->def, sizeof o->def, "(%s, %s)", a, b);
        else snprintf(o->def, sizeof o->def, "(%s, %s, %s)%s", a, b, c, (s->flags & SOCKF_ANGLE) ? "°" : "");
    } else if (s->type == SOCK_COLOR) {
        fmt_num(a, sizeof a, s->def[0]);
        fmt_num(b, sizeof b, s->def[1]);
        fmt_num(c, sizeof c, s->def[2]);
        snprintf(o->def, sizeof o->def, "(%s, %s, %s)", a, b, c);
    } else if (s->flags & SOCKF_ANGLE) {
        fmt_num(a, sizeof a, s->def[0] * 57.29578f);
        snprintf(o->def, sizeof o->def, "%s°", a);
    } else {
        fmt_num(o->def, sizeof o->def, s->def[0]);
    }
}

static void view_from_nodedef(const NodeDef* d, DocNodeView* v, int tree_kind) {
    memset(v, 0, sizeof *v);
    snprintf(v->key, sizeof v->key, "%s", d->idname);
    v->label = d->label;
    v->category = node_category_label(d->category);
    v->category_index = d->category;
    v->header = node_category_color(d->category);
    v->width = d->width;
    v->tree_kind = tree_kind;
    v->nin = d->nin < DOCN_MAX_SOCKETS ? d->nin : DOCN_MAX_SOCKETS;
    v->nout = d->nout < DOCN_MAX_SOCKETS ? d->nout : DOCN_MAX_SOCKETS;
    for (int i = 0; i < v->nin; i++) socket_from_def(&v->in[i], &d->in[i], true);
    for (int i = 0; i < v->nout; i++) socket_from_def(&v->out[i], &d->out[i], false);
    v->nprops = d->nprops < DOCN_MAX_PROPS ? d->nprops : DOCN_MAX_PROPS;
    for (int i = 0; i < v->nprops; i++) {
        v->props[i].label = d->props[i].label;
        v->props[i].items = d->props[i].items;
        v->props[i].count = d->props[i].count;
        v->props[i].def = d->props[i].def;
    }
    v->npanels = d->npanels;
    for (int i = 0; i < d->npanels && i < 8; i++) v->panels[i] = d->panels[i];
}

// Shader (materials) and World: the Shader Editor's Add menu filtered by the tree.
static int shader_list(const NodeDef** out, bool world) {
    static const NodeDef* all[512];
    int n = node_def_list(all, 512), k = 0;
    for (int i = 0; i < n; i++) {
        int t = all[i]->type;
        if (t >= CMP_NODE_FIRST) continue;
        if (world ? node_type_in_world(t) : node_type_in_material(t)) out[k++] = all[i];
    }
    return k;
}

static int shader_count(void) {
    static const NodeDef* l[512];
    return shader_list(l, false);
}
static bool shader_get(int i, DocNodeView* v) {
    static const NodeDef* l[512];
    int n = shader_list(l, false);
    if (i < 0 || i >= n) return false;
    view_from_nodedef(l[i], v, DOCN_TREE_SHADER);
    return true;
}
static int world_count(void) {
    static const NodeDef* l[512];
    return shader_list(l, true);
}
static bool world_get(int i, DocNodeView* v) {
    static const NodeDef* l[512];
    int n = shader_list(l, true);
    if (i < 0 || i >= n) return false;
    view_from_nodedef(l[i], v, DOCN_TREE_WORLD);
    return true;
}

static int comp_count(void) {
    const NodeDef* l[256];
    return cmp_node_add_list(l, 256);
}
static bool comp_get(int i, DocNodeView* v) {
    const NodeDef* l[256];
    int n = cmp_node_add_list(l, 256);
    if (i < 0 || i >= n) return false;
    view_from_nodedef(l[i], v, DOCN_TREE_COMPOSITOR);
    return true;
}

// Simulation (the Simulation workspace, simnodes.c): drawn only (DOCN_TREE_OTHER); the flow sockets in the colour of their
// kind, as the editor draws them.
static int sim_count(void) {
    const NodeDef* l[SIM_NODE_TYPE_COUNT];
    return simnode_add_list(l, SIM_NODE_TYPE_COUNT);
}
static bool sim_get(int i, DocNodeView* v) {
    const NodeDef* l[SIM_NODE_TYPE_COUNT];
    int n = simnode_add_list(l, SIM_NODE_TYPE_COUNT);
    if (i < 0 || i >= n) return false;
    const NodeDef* d = l[i];
    view_from_nodedef(d, v, DOCN_TREE_OTHER);
    for (int k = 0; k < v->nin; k++)
        if (d->in[k].type == SOCK_SHADER) v->in[k].color = simnode_flow_color(d->in[k].kind);
    for (int k = 0; k < v->nout; k++)
        if (d->out[k].type == SOCK_SHADER) v->out[k].color = simnode_flow_color(d->out[k].kind);
    return true;
}

// Crowd (the Crowd workspace, crowd_nodes.c): drawn only, the flow sockets in the colour of their kind.
static int crowd_doc_count(void) {
    const NodeDef* l[CROWD_NODE_TYPE_COUNT];
    return crowdnode_add_list(l, CROWD_NODE_TYPE_COUNT);
}
static bool crowd_doc_get(int i, DocNodeView* v) {
    const NodeDef* l[CROWD_NODE_TYPE_COUNT];
    int n = crowdnode_add_list(l, CROWD_NODE_TYPE_COUNT);
    if (i < 0 || i >= n) return false;
    const NodeDef* d = l[i];
    view_from_nodedef(d, v, DOCN_TREE_OTHER);
    for (int k = 0; k < v->nin; k++)
        if (d->in[k].type == SOCK_SHADER) v->in[k].color = crowdnode_flow_color(d->in[k].kind);
    for (int k = 0; k < v->nout; k++)
        if (d->out[k].type == SOCK_SHADER) v->out[k].color = crowdnode_flow_color(d->out[k].kind);
    return true;
}

// Geometry (Geometry Nodes, geonodes.c): the geometry node types only (the shared shader types are in the shader family),
// drawn only; the geometry sockets in their color. Group Input / Output share Blender's idnames with the compositor's:
// their keys get "Geo." in front.
static int geo_doc_list(const NodeDef** out, int cap) {
    const NodeDef* all[GEO_NODE_TYPE_COUNT + 64];
    int n = geonode_add_list(all, GEO_NODE_TYPE_COUNT + 64), k = 0;
    for (int i = 0; i < n && k < cap; i++)
        if (all[i]->type >= GEO_NODE_FIRST) out[k++] = all[i];
    return k;
}
static int geo_doc_count(void) {
    const NodeDef* l[GEO_NODE_TYPE_COUNT];
    return geo_doc_list(l, GEO_NODE_TYPE_COUNT);
}
static bool geo_doc_get(int i, DocNodeView* v) {
    const NodeDef* l[GEO_NODE_TYPE_COUNT];
    int n = geo_doc_list(l, GEO_NODE_TYPE_COUNT);
    if (i < 0 || i >= n) return false;
    const NodeDef* d = l[i];
    view_from_nodedef(d, v, DOCN_TREE_OTHER);
    if (d->type == GEO_NODE_GROUP_INPUT || d->type == GEO_NODE_GROUP_OUTPUT) snprintf(v->key, sizeof v->key, "Geo.%s", d->idname);
    for (int k = 0; k < v->nin; k++)
        if (d->in[k].kind == GEOF_GEOMETRY) v->in[k].color = geonode_flow_color(d->in[k].kind);
    for (int k = 0; k < v->nout; k++)
        if (d->out[k].kind == GEOF_GEOMETRY) v->out[k].color = geonode_flow_color(d->out[k].kind);
    return true;
}

static int ag_count(void) { return AGN_TYPE_COUNT; }
static bool ag_get(int i, DocNodeView* v) {
    const AgNodeDef* d = ag_node_def(i);
    if (!d) return false;
    memset(v, 0, sizeof *v);
    snprintf(v->key, sizeof v->key, "AnimGraph.%s", d->idname);
    v->label = d->label;
    v->category = ag_category_label(d->category);
    v->category_index = d->category;
    v->header = ag_category_color(d->category);
    v->width = d->width;
    v->tree_kind = DOCN_TREE_OTHER;
    v->nin = d->nin;
    for (int k = 0; k < d->nin && k < DOCN_MAX_SOCKETS; k++) {
        DocNodeSocket* s = &v->in[k];
        s->label = d->in[k].label;
        s->name = d->in[k].label;
        s->color = ag_socket_color(d->in[k].type);
        s->linkable = true;
        if (d->in[k].type == AGS_VALUE) fmt_num(s->def, sizeof s->def, d->in[k].def);
    }
    if (d->out >= 0) {
        v->nout = 1;
        v->out[0].label = d->out == AGS_POSE ? N_("Pose") : N_("Valor");
        v->out[0].name = d->out == AGS_POSE ? "Pose" : "Value";
        v->out[0].color = ag_socket_color(d->out);
        v->out[0].linkable = true;
    }
    return true;
}

#define MAX_FAMILIES 16
static DocNodeFamily g_families[MAX_FAMILIES] = {
    { "shader", N_("Shader (materiais)"), shader_count, shader_get },
    { "world", N_("Mundo"), world_count, world_get },
    { "compositor", N_("Compositor"), comp_count, comp_get },
    { "animgraph", N_("AnimGraph"), ag_count, ag_get },
    { "simulation", N_("Simulação"), sim_count, sim_get },
    { "crowd", N_("Multidão"), crowd_doc_count, crowd_doc_get },
    { "geometry", N_("Geometria"), geo_doc_count, geo_doc_get },
};
#define BUILTIN_FAMILIES 7
static int g_family_count = BUILTIN_FAMILIES;

int docs_node_family_count(void) { return g_family_count; }
const DocNodeFamily* docs_node_family(int i) { return i >= 0 && i < g_family_count ? &g_families[i] : NULL; }

bool docs_node_family_register(const DocNodeFamily* f) {
    if (!f || g_family_count >= MAX_FAMILIES) return false;
    for (int i = 0; i < g_family_count; i++)
        if (!strcmp(g_families[i].id, f->id)) return false;
    g_families[g_family_count++] = *f;
    return true;
}

bool docs_node_family_unregister(const char* id) {
    for (int i = BUILTIN_FAMILIES; i < g_family_count; i++)
        if (!strcmp(g_families[i].id, id)) {
            memmove(&g_families[i], &g_families[i + 1], sizeof *g_families * (size_t)(g_family_count - i - 1));
            g_family_count--;
            return true;
        }
    return false;
}

int docs_node_family_of(const char* key) {
    DocNodeView* v = malloc(sizeof *v);
    if (!v) return -1;
    int found = -1;
    for (int f = 0; f < g_family_count && found < 0; f++) {
        int n = g_families[f].count();
        for (int i = 0; i < n && found < 0; i++)
            if (g_families[f].get(i, v) && !strcmp(v->key, key)) found = f;
    }
    free(v);
    return found;
}

bool docs_node_view(const char* key, DocNodeView* out) {
    for (int f = 0; f < g_family_count; f++) {
        int n = g_families[f].count();
        for (int i = 0; i < n; i++)
            if (g_families[f].get(i, out) && !strcmp(out->key, key)) return true;
    }
    return false;
}

// --- Parser ------------------------------------------------------------------------------------------------------

static char* dup_range(const char* a, const char* b) {
    while (a < b && (*a == ' ' || *a == '\t')) a++;
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r')) b--;
    size_t n = (size_t)(b - a);
    char* s = malloc(n + 1);
    if (!s) return NULL;
    memcpy(s, a, n);
    s[n] = '\0';
    return s;
}

static void append_text(char** s, const char* more) {
    size_t a = strlen(*s), b = strlen(more);
    char* n = realloc(*s, a + b + 2);
    if (!n) return;
    n[a] = ' ';
    memcpy(n + a + 1, more, b + 1);
    *s = n;
}

static void set_error(DocNodes* d, int line, const char* what) {
    if (!d->error[0]) snprintf(d->error, sizeof d->error, "linha %d: %s", line, what);
}

static DocNodeLine* line_push(DocNodes* d, int type, char* key, char* text) {
    if (d->line_count == d->line_cap) {
        int cap = d->line_cap ? d->line_cap * 2 : 1024;
        DocNodeLine* n = realloc(d->lines, sizeof *n * (size_t)cap);
        if (!n) {
            free(key);
            free(text);
            return NULL;
        }
        d->lines = n;
        d->line_cap = cap;
    }
    DocNodeLine* l = &d->lines[d->line_count++];
    l->type = type;
    l->key = key;
    l->text = text ? text : dup_range("", "");
    return l;
}

static void close_entry(DocNodes* d) {
    if (d->entry_count > 0) {
        DocNodeEntry* e = &d->entries[d->entry_count - 1];
        if (e->line_count < 0) e->line_count = d->line_count - e->first_line;
    }
}

bool docs_nodes_parse(DocNodes* d, const char* text) {
    memset(d, 0, sizeof *d);
    d->common = -1;
    if (!text) return false;
    int cap = 0, line_no = 0, open = -1;
    const char* p = text;
    if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB && (unsigned char)p[2] == 0xBF) p += 3;
    while (*p) {
        const char* e = p;
        while (*e && *e != '\n') e++;
        const char* next = *e ? e + 1 : e;
        const char* end = e;
        if (end > p && end[-1] == '\r') end--;
        line_no++;
        const char* s = p;
        while (s < end && (*s == ' ' || *s == '\t')) s++;
        bool indented = s > p;
        p = next;
        if (s == end) {
            open = -1;
            continue;
        }
        if (s[0] == '#') { // comment
            open = -1;
            continue;
        }
        if (!strncmp(s, "@node ", 6)) {
            close_entry(d);
            if (d->entry_count == cap) {
                cap = cap ? cap * 2 : 256;
                DocNodeEntry* n = realloc(d->entries, sizeof *n * (size_t)cap);
                if (!n) return false;
                d->entries = n;
            }
            DocNodeEntry* en = &d->entries[d->entry_count++];
            memset(en, 0, sizeof *en);
            en->key = dup_range(s + 6, end);
            en->tags = dup_range("", "");
            en->example = dup_range("", "");
            en->first_line = d->line_count;
            en->line_count = -1;
            en->source_line = line_no;
            if (!strcmp(en->key, "*")) d->common = d->entry_count - 1;
            for (int j = 0; j < d->entry_count - 1; j++)
                if (!strcmp(d->entries[j].key, en->key)) set_error(d, line_no, "@node repetido");
            open = -1;
            continue;
        }
        if (d->entry_count == 0) {
            set_error(d, line_no, "texto antes do primeiro @node");
            continue;
        }
        DocNodeEntry* en = &d->entries[d->entry_count - 1];
        if (s[0] == '@') {
            open = -1;
            if (!strncmp(s, "@tags ", 6)) {
                free(en->tags);
                en->tags = dup_range(s + 6, end);
            } else if (!strncmp(s, "@example ", 9)) {
                free(en->example);
                en->example = dup_range(s + 9, end);
            } else {
                set_error(d, line_no, "@comando desconhecido");
            }
            continue;
        }
        // in / out / prop <key>: text
        int st = -1, skip = 0;
        if (!strncmp(s, "in ", 3)) st = DNL_IN, skip = 3;
        else if (!strncmp(s, "out ", 4)) st = DNL_OUT, skip = 4;
        else if (!strncmp(s, "prop ", 5)) st = DNL_PROP, skip = 5;
        if (st >= 0) {
            const char* colon = NULL;
            for (const char* q = s + skip; q < end; q++)
                if (*q == ':' && (q + 1 == end || q[1] == ' ')) {
                    colon = q;
                    break;
                }
            if (!colon) {
                set_error(d, line_no, "in/out/prop sem ': '");
                continue;
            }
            line_push(d, st, dup_range(s + skip, colon), dup_range(colon + 1, end));
            open = d->line_count - 1;
            continue;
        }
        if (s[0] == '-' && s + 1 < end && s[1] == ' ') {
            line_push(d, DNL_TIP, NULL, dup_range(s + 2, end));
            open = d->line_count - 1;
            continue;
        }
        if (s[0] == '>') {
            char* t = dup_range(s + 1, end);
            if (open >= 0 && d->lines[open].type == DNL_NOTE) {
                append_text(&d->lines[open].text, t);
                free(t);
            } else {
                line_push(d, DNL_NOTE, NULL, t);
                open = d->line_count - 1;
            }
            continue;
        }
        char* t = dup_range(s, end);
        if (open >= 0 && (d->lines[open].type == DNL_PARA || d->lines[open].type == DNL_NOTE || indented)) {
            append_text(&d->lines[open].text, t);
            free(t);
        } else {
            line_push(d, DNL_PARA, NULL, t);
            open = d->line_count - 1;
        }
    }
    close_entry(d);
    return d->error[0] == '\0';
}

void docs_nodes_free(DocNodes* d) {
    for (int i = 0; i < d->line_count; i++) {
        free(d->lines[i].key);
        free(d->lines[i].text);
    }
    for (int i = 0; i < d->entry_count; i++) {
        free(d->entries[i].key);
        free(d->entries[i].tags);
        free(d->entries[i].example);
    }
    free(d->lines);
    free(d->entries);
    memset(d, 0, sizeof *d);
    d->common = -1;
}

const DocNodes* docs_nodes_get(int lang) {
    static DocNodes docs[LANG_COUNT];
    static bool parsed[LANG_COUNT];
    if (lang < 0 || lang >= LANG_COUNT) lang = LANG_PT_BR;
    if (!parsed[lang]) {
        docs_nodes_parse(&docs[lang], docs_nodes_source(lang));
        parsed[lang] = true;
    }
    return &docs[lang];
}

int docs_nodes_find(const DocNodes* d, const char* key) {
    if (!key) return -1;
    for (int i = 0; i < d->entry_count; i++)
        if (!strcmp(d->entries[i].key, key)) return i;
    return -1;
}

// A line key names the socket: its Blender name, its identifier or its interface label (msgid).
static bool key_names_socket(const char* key, const DocNodeSocket* s) {
    return (s->name && !strcmp(key, s->name)) || (s->ident && !strcmp(key, s->ident)) || (s->label && !strcmp(key, s->label));
}

static const char* entry_lookup(const DocNodes* d, int entry, const DocNodeView* v, int type, int index) {
    if (entry < 0 || entry >= d->entry_count) return NULL;
    const DocNodeEntry* e = &d->entries[entry];
    for (int l = e->first_line; l < e->first_line + e->line_count; l++) {
        const DocNodeLine* ln = &d->lines[l];
        if (ln->type != type) continue;
        if (type == DNL_PROP) {
            if (!strcmp(ln->key, v->props[index].label)) return ln->text;
        } else if (key_names_socket(ln->key, type == DNL_IN ? &v->in[index] : &v->out[index])) {
            return ln->text;
        }
    }
    return NULL;
}

const char* docs_node_socket_text(const DocNodes* d, int entry, const DocNodeView* v, int type, int index) {
    const char* t = entry_lookup(d, entry, v, type, index);
    return t ? t : entry_lookup(d, d->common, v, type, index);
}

const char* docs_node_summary(const DocNodes* d, int entry) {
    if (entry < 0 || entry >= d->entry_count) return "";
    const DocNodeEntry* e = &d->entries[entry];
    for (int l = e->first_line; l < e->first_line + e->line_count; l++)
        if (d->lines[l].type == DNL_PARA) return d->lines[l].text;
    return "";
}

// --- Examples ----------------------------------------------------------------------------------------------------

// The socket of a view by name / identifier / label / index; -1.
static int find_socket(const DocNodeSocket* socks, int n, const char* name) {
    for (int i = 0; i < n; i++)
        if (socks[i].linkable && key_names_socket(name, &socks[i])) return i;
    char* end;
    long k = strtol(name, &end, 10);
    if (end != name && *end == '\0' && k >= 0 && k < n) return (int)k;
    return -1;
}

// "Key#2:Socket" -> the node (added when new) and the socket name.
static int example_node(DocExample* ex, const char* tok, char* sock, size_t cap) {
    const char* colon = strrchr(tok, ':');
    if (!colon) return -1;
    snprintf(sock, cap, "%s", colon + 1);
    char key[DOCN_KEY_LEN + 8];
    size_t n = (size_t)(colon - tok);
    if (n >= sizeof key) return -1;
    memcpy(key, tok, n);
    key[n] = '\0';
    for (int i = 0; i < ex->node_count; i++)
        if (!strcmp(ex->nodes[i].key, key)) return i;
    if (ex->node_count >= DOCN_EX_MAX_NODES) return -1;
    DocExampleNode* en = &ex->nodes[ex->node_count];
    memset(en, 0, sizeof *en);
    snprintf(en->key, sizeof en->key, "%s", key);
    return ex->node_count++;
}

// The node's type key without the "#n" suffix.
static void base_key(const char* key, char* out, size_t cap) {
    snprintf(out, cap, "%s", key);
    char* h = strchr(out, '#');
    if (h) *h = '\0';
}

static char* trim(char* s) {
    while (*s == ' ' || *s == '\t') s++;
    char* e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t')) *--e = '\0';
    return s;
}

bool docs_example_parse(const char* text, DocExample* ex) {
    memset(ex, 0, sizeof *ex);
    if (!text || !text[0]) {
        snprintf(ex->error, sizeof ex->error, "%s", "sem exemplo");
        return false;
    }
    char buf[1024];
    snprintf(buf, sizeof buf, "%s", text);
    DocNodeView* va = malloc(sizeof *va);
    DocNodeView* vb = malloc(sizeof *vb);
    if (!va || !vb) {
        free(va);
        free(vb);
        return false;
    }
    bool ok = true;
    char* save = NULL;
    for (char* part = strtok_s(buf, ";", &save); part && ok; part = strtok_s(NULL, ";", &save)) {
        char* gt = strchr(part, '>');
        if (!gt) {
            // a lone node ("Key:")
            char sock[64];
            char* t = trim(part);
            if (!*t) continue;
            char tok[96];
            snprintf(tok, sizeof tok, "%s%s", t, strchr(t, ':') ? "" : ":");
            if (example_node(ex, tok, sock, sizeof sock) < 0) {
                snprintf(ex->error, sizeof ex->error, "node inválido: %s", t);
                ok = false;
            }
            continue;
        }
        *gt = '\0';
        char *a = trim(part), *b = trim(gt + 1);
        char sa[64], sb[64];
        int na = example_node(ex, a, sa, sizeof sa), nb = example_node(ex, b, sb, sizeof sb);
        if (na < 0 || nb < 0 || ex->link_count >= DOCN_EX_MAX_LINKS) {
            snprintf(ex->error, sizeof ex->error, "ligação inválida: %s > %s", a, b);
            ok = false;
            break;
        }
        char ka[DOCN_KEY_LEN], kb[DOCN_KEY_LEN];
        base_key(ex->nodes[na].key, ka, sizeof ka);
        base_key(ex->nodes[nb].key, kb, sizeof kb);
        if (!docs_node_view(ka, va) || !docs_node_view(kb, vb)) {
            snprintf(ex->error, sizeof ex->error, "node desconhecido: %s / %s", ka, kb);
            ok = false;
            break;
        }
        int so = find_socket(va->out, va->nout, sa), si = find_socket(vb->in, vb->nin, sb);
        if (so < 0 || si < 0) {
            snprintf(ex->error, sizeof ex->error, "socket desconhecido: %s:%s > %s:%s", ka, sa, kb, sb);
            ok = false;
            break;
        }
        DocExampleLink* l = &ex->links[ex->link_count++];
        l->from = na;
        l->from_sock = so;
        l->to = nb;
        l->to_sock = si;
    }
    // Every lone node must be a known type too.
    for (int i = 0; i < ex->node_count && ok; i++) {
        char k[DOCN_KEY_LEN];
        base_key(ex->nodes[i].key, k, sizeof k);
        if (!docs_node_view(k, va)) {
            snprintf(ex->error, sizeof ex->error, "node desconhecido: %s", k);
            ok = false;
        }
    }
    free(va);
    free(vb);
    if (!ok) return false;
    // Layout: a node's column is one more than the deepest node feeding it (sources on the left).
    for (int pass = 0; pass < DOCN_EX_MAX_NODES; pass++)
        for (int l = 0; l < ex->link_count; l++) {
            DocExampleLink* k = &ex->links[l];
            if (ex->nodes[k->to].column < ex->nodes[k->from].column + 1) ex->nodes[k->to].column = ex->nodes[k->from].column + 1;
        }
    int rows[DOCN_EX_MAX_NODES + 1] = { 0 };
    for (int i = 0; i < ex->node_count; i++) {
        int c = ex->nodes[i].column;
        if (c > DOCN_EX_MAX_NODES) c = ex->nodes[i].column = DOCN_EX_MAX_NODES;
        ex->nodes[i].row = rows[c]++;
        if (c + 1 > ex->columns) ex->columns = c + 1;
    }
    return true;
}

// --- Search ------------------------------------------------------------------------------------------------------

static int count_in(const char* folded, const char* w) {
    int n = 0;
    size_t len = strlen(w);
    for (const char* p = strstr(folded, w); p; p = strstr(p + len, w)) n++;
    return n;
}

static char* folded(const char* s) {
    size_t cap = strlen(s) * 2 + 1;
    char* f = malloc(cap);
    if (f) docs_fold(s, f, cap);
    return f;
}

int docs_node_search(int lang, const char* query, DocNodeHit* out, int max) {
    char qbuf[128];
    docs_fold(query, qbuf, sizeof qbuf);
    const char* w[8];
    int nw = 0;
    char* save = NULL;
    for (char* t = strtok_s(qbuf, " \t", &save); t && nw < 8; t = strtok_s(NULL, " \t", &save)) w[nw++] = t;
    if (nw == 0) return 0;
    const DocNodes* d = docs_nodes_get(lang);
    DocNodeView* v = malloc(sizeof *v);
    if (!v) return 0;
    int count = 0;
    for (int f = 0; f < g_family_count; f++) {
        int n = g_families[f].count();
        for (int i = 0; i < n; i++) {
            if (!g_families[f].get(i, v)) continue;
            bool seen = false; // a node listed by an earlier family (World repeats the Shader's)
            for (int h = 0; h < count && !seen; h++) seen = !strcmp(out[h].key, v->key);
            if (seen) continue;
            int entry = docs_nodes_find(d, v->key);
            char* label = folded(tr(v->label));
            char* key = folded(v->key);
            char* cat = folded(tr(v->category));
            char* tags = folded(entry >= 0 ? d->entries[entry].tags : "");
            char* summary = folded(entry >= 0 ? docs_node_summary(d, entry) : "");
            int score = 0;
            bool all = label && key && cat && tags && summary;
            for (int k = 0; k < nw && all; k++) {
                int a = count_in(label, w[k]), b = count_in(key, w[k]), c = count_in(tags, w[k]), e = count_in(cat, w[k]),
                    g = count_in(summary, w[k]);
                if (a + b + c + e + g == 0) all = false;
                score += a * 40 + b * 20 + c * 15 + e * 5 + (g < 5 ? g : 5) * 3;
                if (!strncmp(label, w[k], strlen(w[k]))) score += 30;
            }
            free(label);
            free(key);
            free(cat);
            free(tags);
            free(summary);
            if (!all) continue;
            DocNodeHit hit;
            snprintf(hit.key, sizeof hit.key, "%s", v->key);
            hit.family = f;
            hit.score = score;
            int at = count < max ? count : max;
            while (at > 0 && out[at - 1].score < score) at--;
            if (at >= max) continue;
            int last = count < max ? count : max - 1;
            memmove(&out[at + 1], &out[at], sizeof *out * (size_t)(last - at));
            out[at] = hit;
            if (count < max) count++;
        }
    }
    free(v);
    return count;
}

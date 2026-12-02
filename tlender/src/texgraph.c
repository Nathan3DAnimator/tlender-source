// Texture graphs (texgraph.h, plan item I33): the node types (made from texgen's table), the evaluation, the export and
// the scene's list of graphs.
#include "texgraph.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "animprop.h"
#include "i18n.h"
#include "image.h"
#include "imagelib.h"
#include "imageout.h"
#include "platform.h"
#include "platform_files.h"
#include "scene.h"
#include "texgen.h"
#include "anim.h"
#include "tasks.h"

// ======================================================================================================================
// Node types
// ======================================================================================================================

#define TEXG_OWN_COUNT (TEXG_NODE_END - TEX_NODE_FIRST)
#define TEXG_KERNEL_CAP 160
#define TEXG_ENUM_CAP 16

static NodeDef g_own[TEXG_OWN_COUNT];
static const char* g_own_desc[TEXG_OWN_COUNT];
static NodeDef* g_kern;             // texgen_count() of them
static char (*g_kern_idname)[64];
static char* g_items_text;          // the enum items, split ('|' -> '\0')
static const char** g_items;        // pointers into g_items_text
static int g_kern_count;
static int g_kern_seed_sock[TEXG_KERNEL_CAP]; // the "Semente" socket of each kernel node, -1
static bool g_ready;

static const char* const USAGE_LABELS[TEXG_USE_COUNT] = { N_("Cor base"), N_("Normal"), N_("Rugosidade"), N_("Metálico"), N_("Altura"),
                                                         N_("Oclusão de ambiente"), N_("Emissão"), N_("Opacidade"), N_("Outro") };
static const char* const USAGE_IDS[TEXG_USE_COUNT] = { "basecolor", "normal", "roughness", "metallic", "height", "ao", "emissive",
                                                      "opacity", "output" };
static const char* const BLEND_LABELS[TGBL_COUNT] = { N_("Copiar"), N_("Somar"), N_("Subtrair"), N_("Multiplicar"), N_("Máximo"),
                                                     N_("Mínimo"), N_("Tela"), N_("Sobrepor") };
static const char* const UNIFORM_LABELS[2] = { N_("Cinza"), N_("Cor") };

const char* texgraph_usage_id(int usage) { return usage >= 0 && usage < TEXG_USE_COUNT ? USAGE_IDS[usage] : "output"; }
bool texgraph_usage_is_color(int usage) { return usage == TEXG_USE_BASECOLOR || usage == TEXG_USE_EMISSIVE; }

static SocketDef* img_in(NodeDef* d, const char* name, const char* label) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->flags = SOCKF_HIDE_VALUE;
    s->kind = TEXF_IMAGE;
    return s;
}
static void img_out(NodeDef* d, const char* name, const char* label) {
    SocketDef* s = &d->out[d->nout++];
    s->name = name;
    s->label = label;
    s->type = SOCK_SHADER;
    s->kind = TEXF_IMAGE;
}
static SocketDef* val_in(NodeDef* d, const char* name, const char* label, int type, int flags) {
    SocketDef* s = &d->in[d->nin++];
    s->name = name;
    s->label = label;
    s->type = (uint8_t)type;
    s->flags = (uint16_t)(flags | SOCKF_NO_LINK);
    return s;
}
static void menu_in(NodeDef* d, const char* name, const char* label, const char* const* items, int count, int def) {
    SocketDef* s = val_in(d, name, label, SOCK_FLOAT, SOCKF_MENU);
    s->items = items;
    s->nitems = count;
    s->def[0] = (float)def;
}

static NodeDef* own_begin(int type, const char* idname, const char* label, int category, float width, const char* desc) {
    NodeDef* d = &g_own[type - TEX_NODE_FIRST];
    memset(d, 0, sizeof *d);
    d->type = type, d->idname = idname, d->label = label, d->category = category, d->width = width;
    g_own_desc[type - TEX_NODE_FIRST] = desc;
    return d;
}

static void build(void) {
    if (g_ready) return;
    g_ready = true;
    NodeDef* d = own_begin(TEXG_NODE_OUTPUT, "TlenderTexOutput", N_("Saída"), NODECAT_TEX_OUTPUT, 150,
                           N_("Um mapa do material: a imagem ligada nele vai para um arquivo com o nome do grafo e o uso"));
    img_in(d, "Image", N_("Imagem"));
    menu_in(d, "Usage", N_("Uso"), USAGE_LABELS, TEXG_USE_COUNT, TEXG_USE_BASECOLOR);
    d = own_begin(TEXG_NODE_UNIFORM, "TlenderTexUniform", N_("Cor uniforme"), NODECAT_TEX_INPUT, 150,
                  N_("Uma imagem de uma cor só (cinza ou colorida)"));
    menu_in(d, "Channels", N_("Canais"), UNIFORM_LABELS, 2, 0);
    SocketDef* s = val_in(d, "Color", N_("Cor"), SOCK_COLOR, 0);
    s->def[0] = s->def[1] = s->def[2] = 0.5f, s->def[3] = 1.0f;
    img_out(d, "Image", N_("Imagem"));
    d = own_begin(TEXG_NODE_BLEND, "TlenderTexBlend", N_("Misturar"), NODECAT_TEX_BLEND, 160,
                  N_("O primeiro plano sobre o fundo por um modo, com a opacidade e a máscara (sem máscara: inteira)"));
    img_in(d, "Foreground", N_("Primeiro plano"));
    img_in(d, "Background", N_("Fundo"));
    img_in(d, "Mask", N_("Máscara"));
    menu_in(d, "Mode", N_("Modo"), BLEND_LABELS, TGBL_COUNT, TGBL_COPY);
    s = val_in(d, "Opacity", N_("Opacidade"), SOCK_FLOAT, SOCKF_FACTOR);
    s->def[0] = 1.0f, s->min = 0.0f, s->max = 1.0f;
    img_out(d, "Image", N_("Imagem"));

    // the kernels: one node type per texgen entry, its parameters as sockets
    int n = texgen_count();
    if (n > TEXG_KERNEL_CAP) n = TEXG_KERNEL_CAP;
    g_kern = calloc((size_t)n, sizeof *g_kern);
    g_kern_idname = calloc((size_t)n, sizeof *g_kern_idname);
    size_t text = 0;
    for (int i = 0; i < n; i++) {
        const TexGenDef* k = texgen_def(i);
        for (int p = 0; p < k->param_count; p++)
            if (k->params[p].type == TGP_ENUM && k->params[p].items) text += strlen(k->params[p].items) + 1;
    }
    g_items_text = malloc(text + 1);
    g_items = calloc(text + 1, sizeof *g_items);
    if (!g_kern || !g_kern_idname || !g_items_text || !g_items) return;
    size_t at = 0, ai = 0;
    for (int i = 0; i < n; i++) {
        const TexGenDef* k = texgen_def(i);
        NodeDef* kd = &g_kern[i];
        memset(kd, 0, sizeof *kd);
        snprintf(g_kern_idname[i], sizeof g_kern_idname[i], "TlenderTex_%s", k->id);
        kd->type = TEXG_NODE_KERNEL + i;
        kd->idname = g_kern_idname[i];
        kd->label = k->name_msgid;
        kd->category = k->kind == TEXGEN_GENERATOR ? NODECAT_TEX_GENERATOR : k->kind == TEXGEN_PROCEDURAL ? NODECAT_TEX_PROCEDURAL : NODECAT_TEX_FILTER;
        kd->width = 170;
        g_kern_seed_sock[i] = -1;
        if (k->kind == TEXGEN_FILTER) img_in(kd, "Image", N_("Imagem"));
        for (int p = 0; p < k->param_count && kd->nin < NODE_MAX_IN - 1; p++) {
            const TexGenParam* tp = &k->params[p];
            SocketDef* so = NULL;
            switch (tp->type) {
            case TGP_FLOAT: so = val_in(kd, tp->id, tp->label_msgid, SOCK_FLOAT, 0); break;
            case TGP_INT: so = val_in(kd, tp->id, tp->label_msgid, SOCK_FLOAT, SOCKF_INT); break;
            case TGP_BOOL: so = val_in(kd, tp->id, tp->label_msgid, SOCK_FLOAT, SOCKF_BOOL); break;
            case TGP_COLOR: so = val_in(kd, tp->id, tp->label_msgid, SOCK_COLOR, 0); break;
            case TGP_VEC2: so = val_in(kd, tp->id, tp->label_msgid, SOCK_VECTOR, SOCKF_VEC2); break;
            case TGP_ENUM: {
                // split "a|b|c" into its own strings
                const char** first = &g_items[ai];
                int count = 0;
                const char* src = tp->items ? tp->items : "";
                size_t len = strlen(src);
                memcpy(g_items_text + at, src, len + 1);
                char* q = g_items_text + at;
                at += len + 1;
                g_items[ai++] = q, count++;
                for (; *q; q++)
                    if (*q == '|') {
                        *q = 0;
                        g_items[ai++] = q + 1, count++;
                    }
                so = val_in(kd, tp->id, tp->label_msgid, SOCK_FLOAT, SOCKF_MENU);
                so->items = first;
                so->nitems = count;
                break;
            }
            }
            if (!so) continue;
            memcpy(so->def, tp->def, sizeof so->def);
            so->min = tp->min, so->max = tp->max;
        }
        if (k->kind != TEXGEN_FILTER && kd->nin < NODE_MAX_IN) {
            g_kern_seed_sock[i] = kd->nin;
            SocketDef* so = val_in(kd, "seed", N_("Semente"), SOCK_FLOAT, SOCKF_INT);
            so->min = 0, so->max = 100000;
        }
        img_out(kd, "Image", N_("Imagem"));
    }
    g_kern_count = n;
}

const NodeDef* texnode_def(int type) {
    build();
    if (type >= TEX_NODE_FIRST && type < TEXG_NODE_END) return &g_own[type - TEX_NODE_FIRST];
    if (type >= TEXG_NODE_KERNEL && type < TEXG_NODE_KERNEL + g_kern_count) return &g_kern[type - TEXG_NODE_KERNEL];
    return NULL;
}

const NodeDef* texnode_def_by_idname(const char* idname) {
    build();
    if (!idname || strncmp(idname, "TlenderTex", 10) != 0) return NULL;
    for (int i = 0; i < TEXG_OWN_COUNT; i++)
        if (strcmp(g_own[i].idname, idname) == 0) return &g_own[i];
    for (int i = 0; i < g_kern_count; i++)
        if (strcmp(g_kern[i].idname, idname) == 0) return &g_kern[i];
    return NULL;
}

int texnode_add_list(const NodeDef** out, int cap) {
    build();
    int n = 0;
    static const int own_order[] = { TEXG_NODE_UNIFORM, TEXG_NODE_BLEND, TEXG_NODE_OUTPUT };
    for (int i = 0; i < 3 && n < cap; i++) out[n++] = texnode_def(own_order[i]);
    for (int kind = 0; kind < 3; kind++) // procedurals, generators, filters
        for (int i = 0; i < g_kern_count && n < cap; i++) {
            int k = texgen_def(i)->kind;
            int want = kind == 0 ? TEXGEN_PROCEDURAL : kind == 1 ? TEXGEN_GENERATOR : TEXGEN_FILTER;
            if (k == want) out[n++] = &g_kern[i];
        }
    return n;
}

bool texnode_type_supported(int type) { return texnode_def(type) != NULL; }

void texnode_init_defaults(Node* n) { (void)n; }

const char* texnode_description(int type) {
    build();
    if (type >= TEX_NODE_FIRST && type < TEXG_NODE_END) return g_own_desc[type - TEX_NODE_FIRST];
    const TexGenDef* k = texnode_kernel(type);
    if (!k) return "";
    return k->kind == TEXGEN_GENERATOR ? N_("Gerador da texturização: lê os mapas da malha (sem eles, neutros)")
           : k->kind == TEXGEN_PROCEDURAL ? N_("Procedural da texturização, repete sem costura no quadrado")
                                          : N_("Filtro da texturização: imagem -> imagem");
}

const TexGenDef* texnode_kernel(int type) {
    build();
    return type >= TEXG_NODE_KERNEL && type < TEXG_NODE_KERNEL + g_kern_count ? texgen_def(type - TEXG_NODE_KERNEL) : NULL;
}

int texnode_kernel_type(const char* kernel_id) {
    build();
    for (int i = 0; i < g_kern_count; i++)
        if (strcmp(texgen_def(i)->id, kernel_id) == 0) return TEXG_NODE_KERNEL + i;
    return -1;
}

int texnode_param_socket(int type, const char* param_id) {
    const NodeDef* d = texnode_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (d->in[i].kind != TEXF_IMAGE && strcmp(d->in[i].name, param_id) == 0) return i;
    return -1;
}

void texnode_params(const Node* n, float* params, unsigned* seed) {
    const TexGenDef* k = texnode_kernel(n->type);
    if (!k) return;
    texgen_params_default(k, params);
    int sock = k->kind == TEXGEN_FILTER ? 1 : 0;
    for (int p = 0; p < k->param_count && sock < NODE_MAX_IN; p++, sock++) memcpy(&params[p * 4], n->in[sock], 4 * sizeof(float));
    if (seed) {
        int ss = g_kern_seed_sock[n->type - TEXG_NODE_KERNEL];
        *seed = ss >= 0 ? (unsigned)(n->in[ss][0] < 0 ? 0 : n->in[ss][0] + 0.5f) : 0u;
    }
}

float texgraph_blend(int mode, float f, float b) {
    switch (mode) {
    case TGBL_ADD: return f + b;
    case TGBL_SUBTRACT: return b - f;
    case TGBL_MULTIPLY: return f * b;
    case TGBL_MAX: return f > b ? f : b;
    case TGBL_MIN: return f < b ? f : b;
    case TGBL_SCREEN: return 1.0f - (1.0f - f) * (1.0f - b);
    case TGBL_OVERLAY: return b < 0.5f ? 2.0f * f * b : 1.0f - 2.0f * (1.0f - f) * (1.0f - b);
    default: return f;
    }
}

// ======================================================================================================================
// Evaluation
// ======================================================================================================================

typedef struct Eval {
    const NodeTree* t;
    const TexGraphCtx* ctx;
    TexImage* img;   // per node
    uint8_t* state;  // 0 not yet, 1 being made, 2 done
    char* err;
    size_t cap;
} Eval;

static bool eval(Eval* e, int node);

static int link_into(const NodeTree* t, int node, int sock, int* from_sock) {
    int l = nodetree_input_link(t, node, sock);
    if (l < 0) return -1;
    if (from_sock) *from_sock = t->links[l].from_sock;
    return t->links[l].from;
}

static const char* node_name(const Node* n) {
    const NodeDef* d = node_def(n->type);
    return n->label[0] ? n->label : d ? TR(d->label) : "?";
}

// The image linked into an input, evaluated (NULL when nothing is linked; false on an error).
static bool input_image(Eval* e, int node, int sock, const TexImage** out) {
    *out = NULL;
    int from = link_into(e->t, node, sock, NULL);
    if (from < 0) return true;
    if (!eval(e, from)) return false;
    *out = &e->img[from];
    return true;
}

// A channel of an image's texel as RGBA (gray: the value in RGB, alpha 1).
static void texel(const TexImage* im, size_t i, float out[4]) {
    const float* p = im->data + i * (size_t)im->channels;
    if (im->channels == 1) out[0] = out[1] = out[2] = p[0], out[3] = 1.0f;
    else {
        out[0] = p[0], out[1] = p[1], out[2] = p[2];
        out[3] = im->channels >= 4 ? p[3] : 1.0f;
    }
}

static bool eval_blend(Eval* e, int node, TexImage* out) {
    const Node* n = &e->t->nodes[node];
    const TexImage *fg, *bg, *mask;
    if (!input_image(e, node, 0, &fg) || !input_image(e, node, 1, &bg) || !input_image(e, node, 2, &mask)) return false;
    if (!fg || !bg) {
        snprintf(e->err, e->cap, TR("%s: faltam o primeiro plano e o fundo."), node_name(n));
        return false;
    }
    int ch = fg->channels > bg->channels ? fg->channels : bg->channels;
    if (ch == 3) ch = 4;
    if (!teximage_alloc(out, e->ctx->width, e->ctx->height, ch)) return false;
    int mode = (int)(n->in[3][0] + 0.5f);
    float op = n->in[4][0];
    size_t px = (size_t)out->width * out->height;
    for (size_t i = 0; i < px; i++) {
        float f[4], b[4], m[4] = { 1, 1, 1, 1 };
        texel(fg, i, f);
        texel(bg, i, b);
        if (mask) texel(mask, i, m);
        float w = op * m[0];
        float* o = out->data + i * (size_t)ch;
        if (ch == 1) o[0] = b[0] + (texgraph_blend(mode, f[0], b[0]) - b[0]) * w;
        else {
            for (int c = 0; c < 3; c++) o[c] = b[c] + (texgraph_blend(mode, f[c], b[c]) - b[c]) * w;
            o[3] = b[3];
        }
    }
    return true;
}

static bool eval(Eval* e, int node) {
    if (e->state[node] == 2) return true;
    const Node* n = &e->t->nodes[node];
    if (e->state[node] == 1) {
        snprintf(e->err, e->cap, TR("%s: o grafo tem um ciclo."), node_name(n));
        return false;
    }
    e->state[node] = 1;
    TexImage* out = &e->img[node];
    bool ok = true;
    const TexGenDef* k = texnode_kernel(n->type);
    if (n->type == TEXG_NODE_OUTPUT) {
        const TexImage* in;
        ok = input_image(e, node, 0, &in);
        if (ok && !in) {
            snprintf(e->err, e->cap, TR("%s: nada ligado na saída."), node_name(n));
            ok = false;
        }
        if (ok) {
            ok = teximage_alloc(out, in->width, in->height, in->channels);
            if (ok) memcpy(out->data, in->data, (size_t)in->width * in->height * in->channels * sizeof(float));
        }
    } else if (n->type == TEXG_NODE_UNIFORM) {
        int ch = n->in[0][0] >= 0.5f ? 4 : 1;
        ok = teximage_alloc(out, e->ctx->width, e->ctx->height, ch);
        size_t px = ok ? (size_t)out->width * out->height : 0;
        for (size_t i = 0; i < px; i++)
            for (int c = 0; c < ch; c++) out->data[i * ch + c] = n->in[1][c];
    } else if (n->type == TEXG_NODE_BLEND) {
        ok = eval_blend(e, node, out);
    } else if (k) {
        float params[4 * NODE_MAX_IN];
        unsigned seed = 0;
        texnode_params(n, params, &seed);
        TexGenInput in;
        memset(&in, 0, sizeof in);
        in.width = e->ctx->width, in.height = e->ctx->height;
        in.maps = e->ctx->maps;
        in.seed = e->ctx->seed + seed;
        in.uv_scale = 1.0f;
        MeshMapSet none;
        memset(&none, 0, sizeof none);
        if (!in.maps) in.maps = &none;
        if (k->kind == TEXGEN_FILTER) {
            const TexImage* src;
            ok = input_image(e, node, 0, &src);
            if (ok && !src) {
                snprintf(e->err, e->cap, TR("%s: o filtro precisa de uma imagem."), node_name(n));
                ok = false;
            }
            in.src = src;
        }
        char ke[160] = "";
        if (ok && !texgen_eval(k, params, &in, out, ke, sizeof ke)) {
            snprintf(e->err, e->cap, "%s: %s", node_name(n), ke[0] ? ke : TR("falhou."));
            ok = false;
        }
    } else {
        snprintf(e->err, e->cap, TR("%s: node que o grafo de texturas não conhece."), node_name(n));
        ok = false;
    }
    if (!ok && !e->err[0]) snprintf(e->err, e->cap, "%s", TR("Memória insuficiente."));
    e->state[node] = ok ? 2 : 0;
    return ok;
}

bool texgraph_eval_node(const NodeTree* t, int node, const TexGraphCtx* ctx, TexImage* out, char* err, size_t cap) {
    char local[256] = "";
    if (!err || !cap) err = local, cap = sizeof local;
    err[0] = 0;
    memset(out, 0, sizeof *out);
    if (!t || node < 0 || node >= t->node_count || ctx->width < 1 || ctx->height < 1) {
        snprintf(err, cap, "%s", TR("Nada para avaliar."));
        return false;
    }
    Eval e = { t, ctx, calloc((size_t)t->node_count, sizeof(TexImage)), calloc((size_t)t->node_count, 1), err, cap };
    bool ok = e.img && e.state && eval(&e, node);
    if (!e.img || !e.state) snprintf(err, cap, "%s", TR("Memória insuficiente."));
    if (ok) {
        *out = e.img[node];
        memset(&e.img[node], 0, sizeof e.img[node]);
    }
    for (int i = 0; e.img && i < t->node_count; i++) teximage_free(&e.img[i]);
    free(e.img);
    free(e.state);
    return ok;
}

int texgraph_eval_all(const NodeTree* t, const TexGraphCtx* ctx, TexImage* imgs, char* err, size_t cap) {
    char local[256] = "";
    if (!err || !cap) err = local, cap = sizeof local;
    err[0] = 0;
    if (!t || ctx->width < 1 || ctx->height < 1) return 0;
    memset(imgs, 0, sizeof *imgs * (size_t)t->node_count);
    uint8_t* state = calloc((size_t)t->node_count + 1, 1);
    if (!state) return 0;
    Eval e = { t, ctx, imgs, state, err, cap };
    int ok = 0;
    char first[256] = "";
    for (int i = 0; i < t->node_count; i++) {
        if (eval(&e, i)) ok++;
        else if (!first[0]) snprintf(first, sizeof first, "%s", err);
        err[0] = 0;
    }
    snprintf(err, cap, "%s", first);
    free(state);
    return ok;
}

static uint64_t fnv(uint64_t h, const void* p, size_t n) {
    const uint8_t* b = p;
    for (size_t k = 0; k < n; k++) h = (h ^ b[k]) * 1099511628211ull;
    return h;
}

uint64_t texgraph_hash(const NodeTree* t) {
    uint64_t h = 1469598103934665603ull;
#define TGH(p, n) h = fnv(h, (p), (n))
    if (!t) return 0;
    TGH(&t->node_count, sizeof t->node_count);
    for (int i = 0; i < t->node_count; i++) {
        const Node* n = &t->nodes[i];
        TGH(&n->type, sizeof n->type);
        TGH(n->in, sizeof n->in);
        TGH(n->prop, sizeof n->prop);
        TGH(n->label, sizeof n->label);
    }
    TGH(&t->link_count, sizeof t->link_count);
    TGH(t->links, sizeof t->links[0] * (size_t)t->link_count);
#undef TGH
    return h;
}

int texgraph_output_count(const NodeTree* t) {
    int n = 0;
    for (int i = 0; t && i < t->node_count; i++) n += t->nodes[i].type == TEXG_NODE_OUTPUT;
    return n;
}

static void clean(char* s) {
    for (; *s; s++)
        if (*s == '/' || *s == '\\' || *s == ':' || *s == '*' || *s == '?' || *s == '"' || *s == '<' || *s == '>' || *s == '|' || *s == ' ')
            *s = '_';
}

void texgraph_output_name(const NodeTree* t, int node, const char* graph, char* out, size_t cap) {
    const Node* n = &t->nodes[node];
    int usage = (int)(n->in[1][0] + 0.5f);
    char g[TEXG_NAME_LEN];
    snprintf(g, sizeof g, "%s", graph && graph[0] ? graph : "textura");
    if (n->label[0]) snprintf(out, cap, "%s_%s", g, n->label);
    else snprintf(out, cap, "%s_%s", g, texgraph_usage_id(usage));
    clean(out);
}

static float to_linear(float v) {
    v = v < 0 ? 0 : v;
    return v <= 0.04045f ? v / 12.92f : powf((v + 0.055f) / 1.055f, 2.4f);
}

static const char* g_export_suffix = ""; // the bake's frame number before the extension (".0001")

bool texgraph_export(const NodeTree* t, const char* graph, const TexGraphCtx* ctx, const char* folder, int format, int* files,
                     char* err, size_t cap) {
    if (files) *files = 0;
    if (!texgraph_output_count(t)) {
        snprintf(err, cap, "%s", TR("O grafo não tem nenhuma Saída."));
        return false;
    }
    if (!tl_make_dirs(folder)) {
        snprintf(err, cap, "%s", TR("Não foi possível criar a pasta."));
        return false;
    }
    for (int i = 0; i < t->node_count; i++) {
        if (t->nodes[i].type != TEXG_NODE_OUTPUT) continue;
        TexImage im;
        if (!texgraph_eval_node(t, i, ctx, &im, err, cap)) return false;
        int usage = (int)(t->nodes[i].in[1][0] + 0.5f);
        bool exr = format == TEXG_FORMAT_EXR16 || format == TEXG_FORMAT_EXR32;
        size_t px = (size_t)im.width * im.height;
        float* rgb = malloc(px * 3 * sizeof(float));
        float* lin = malloc(px * 3 * sizeof(float));
        float* al = im.channels >= 4 ? malloc(px * sizeof(float)) : NULL;
        bool ok = rgb && lin && (im.channels < 4 || al);
        // the texgen images are bottom row first (UV v up); the files are top row first
        for (size_t y = 0; ok && y < (size_t)im.height; y++)
            for (size_t x = 0; x < (size_t)im.width; x++) {
                size_t src = (size_t)(im.height - 1 - y) * im.width + x, dst = y * im.width + x;
                float c[4];
                texel(&im, src, c);
                for (int k = 0; k < 3; k++) {
                    rgb[dst * 3 + k] = c[k];
                    lin[dst * 3 + k] = texgraph_usage_is_color(usage) ? to_linear(c[k]) : c[k];
                }
                if (al) al[dst] = c[3];
            }
        if (ok) {
            OutputSettings os;
            output_settings_default(&os);
            os.file_format = exr ? IMF_OPEN_EXR : IMF_PNG;
            os.color_mode = im.channels == 1 ? IMC_BW : im.channels >= 4 ? IMC_RGBA : IMC_RGB;
            os.color_depth = format == TEXG_FORMAT_PNG8 ? 8 : format == TEXG_FORMAT_EXR32 ? 32 : 16;
            os.exr_codec = EXR_ZIP;
            OutImage oi = { 0 };
            oi.w = im.width, oi.h = im.height, oi.linear = lin, oi.display = rgb, oi.alpha = al;
            char name[256], path[1400];
            texgraph_output_name(t, i, graph, name, sizeof name);
            snprintf(path, sizeof path, "%s/%s%s%s", folder, name, g_export_suffix, exr ? ".exr" : ".png");
            ok = image_write(path, &oi, &os, err, cap);
        } else snprintf(err, cap, "%s", TR("Memória insuficiente."));
        free(rgb);
        free(lin);
        free(al);
        teximage_free(&im);
        if (!ok) return false;
        if (files) (*files)++;
    }
    return true;
}

static void retarget_keys(Scene* s, const char* from, const char* to);

// ======================================================================================================================
// The scene's graphs
// ======================================================================================================================

int texgraph_count(const Scene* s) { return s->tex_graphs ? s->tex_graphs->count : 0; }
TexGraph* texgraph_at(Scene* s, int i) { return s->tex_graphs && i >= 0 && i < s->tex_graphs->count ? &s->tex_graphs->items[i] : NULL; }
TexGraph* texgraph_active(Scene* s) { return s->tex_graphs ? texgraph_at(s, s->tex_graphs->active) : NULL; }

int texgraph_find(const Scene* s, const char* name) {
    for (int i = 0; i < texgraph_count(s); i++)
        if (strcmp(s->tex_graphs->items[i].name, name) == 0) return i;
    return -1;
}

static void unique_name(const Scene* s, const char* want, int skip, char* out, size_t cap) {
    char base[TEXG_NAME_LEN];
    snprintf(base, sizeof base, "%s", want && want[0] ? want : "Textura");
    size_t len = strlen(base);
    if (len > 4 && base[len - 4] == '.' && base[len - 3] >= '0' && base[len - 3] <= '9' && base[len - 2] >= '0' && base[len - 2] <= '9' &&
        base[len - 1] >= '0' && base[len - 1] <= '9')
        base[len - 4] = 0;
    for (int k = 0; k < 10000; k++) {
        if (k == 0) snprintf(out, cap, "%s", want && want[0] ? want : base);
        else snprintf(out, cap, "%.*s.%03d", TEXG_NAME_LEN - 6, base, k);
        int f = texgraph_find(s, out);
        if (f < 0 || f == skip) return;
    }
}

bool texgraph_append_loaded(Scene* s, const char* name, int size, int seed, int format, NodeTree* tree) {
    if (!s->tex_graphs) {
        s->tex_graphs = calloc(1, sizeof *s->tex_graphs);
        if (!s->tex_graphs) return false;
    }
    TexGraphs* g = s->tex_graphs;
    if (g->count == g->cap) {
        int cap = g->cap ? g->cap * 2 : 4;
        TexGraph* items = realloc(g->items, (size_t)cap * sizeof *items);
        if (!items) return false;
        g->items = items, g->cap = cap;
    }
    TexGraph* it = &g->items[g->count++];
    memset(it, 0, sizeof *it);
    snprintf(it->name, sizeof it->name, "%s", name);
    it->tree = tree;
    it->size = size >= 16 && size <= 8192 ? size : 1024;
    it->seed = seed;
    it->format = format >= 0 && format <= TEXG_FORMAT_EXR32 ? format : TEXG_FORMAT_PNG8;
    return true;
}

int texgraph_new(Scene* s, const char* name) {
    NodeTree* t = malloc(sizeof *t);
    if (!t) return -1;
    nodetree_init(t);
    int u = nodetree_add_node(t, TEXG_NODE_UNIFORM, -220, 0);
    int o = nodetree_add_node(t, TEXG_NODE_OUTPUT, 80, 0);
    if (u >= 0 && o >= 0) nodetree_link(t, u, 0, o, 0);
    char nm[TEXG_NAME_LEN];
    unique_name(s, name, -1, nm, sizeof nm);
    if (!texgraph_append_loaded(s, nm, 1024, 0, TEXG_FORMAT_PNG8, t)) {
        free(t);
        return -1;
    }
    s->tex_graphs->active = s->tex_graphs->count - 1;
    return s->tex_graphs->active;
}

int texgraph_duplicate(Scene* s, int index) {
    TexGraph* g = texgraph_at(s, index);
    if (!g) return -1;
    NodeTree* t = malloc(sizeof *t);
    if (!t) return -1;
    *t = *g->tree;
    char want[TEXG_NAME_LEN + 8], nm[TEXG_NAME_LEN];
    snprintf(want, sizeof want, "%s.001", g->name);
    unique_name(s, want, -1, nm, sizeof nm);
    TexGraph copy = *g;
    if (!texgraph_append_loaded(s, nm, copy.size, copy.seed, copy.format, t)) {
        free(t);
        return -1;
    }
    TexGraph* n = &s->tex_graphs->items[s->tex_graphs->count - 1];
    snprintf(n->folder, sizeof n->folder, "%s", copy.folder);
    n->view_size = copy.view_size;
    s->tex_graphs->active = s->tex_graphs->count - 1;
    return s->tex_graphs->active;
}

void texgraph_remove(Scene* s, int index) {
    TexGraph* g = texgraph_at(s, index);
    if (!g) return;
    free(g->tree);
    TexGraphs* l = s->tex_graphs;
    memmove(&l->items[index], &l->items[index + 1], (size_t)(l->count - index - 1) * sizeof *l->items);
    l->count--;
    if (l->active >= l->count) l->active = l->count - 1;
}

void texgraph_rename(Scene* s, int index, const char* name) {
    TexGraph* g = texgraph_at(s, index);
    if (!g) return;
    char nm[TEXG_NAME_LEN];
    unique_name(s, name, index, nm, sizeof nm);
    char old[TEXG_NAME_LEN];
    snprintf(old, sizeof old, "%s", g->name);
    snprintf(g->name, sizeof g->name, "%s", nm);
    if (strcmp(old, nm) == 0) return;
    retarget_keys(s, old, nm);
    char ap_from[TEXG_NAME_LEN + 32], ap_to[TEXG_NAME_LEN + 32]; // keys and drivers of its nodes (animprop.h)
    snprintf(ap_from, sizeof ap_from, "tex_graphs[\"%s\"]", old);
    snprintf(ap_to, sizeof ap_to, "tex_graphs[\"%s\"]", nm);
    animprop_rename_prefix(s, TL_OWNER_SCENE, ap_from, ap_to);
}

void texgraphs_free(Scene* s) {
    if (!s->tex_graphs) return;
    for (int i = 0; i < s->tex_graphs->count; i++) free(s->tex_graphs->items[i].tree);
    free(s->tex_graphs->items);
    free(s->tex_graphs);
    s->tex_graphs = NULL;
}

typedef struct Packed {
    int count, active;
    TexGraph* items; // the trees packed (nodetree_pack) in place of the tree pointers
} Packed;

void* texgraphs_pack(const Scene* s) {
    int n = texgraph_count(s);
    if (!n) return NULL;
    Packed* p = calloc(1, sizeof *p);
    if (!p) return NULL;
    p->items = calloc((size_t)n, sizeof *p->items);
    if (!p->items) {
        free(p);
        return NULL;
    }
    p->active = s->tex_graphs->active;
    for (int i = 0; i < n; i++) {
        p->items[i] = s->tex_graphs->items[i];
        p->items[i].tree = nodetree_pack(s->tex_graphs->items[i].tree);
        if (!p->items[i].tree) {
            p->count = i;
            texgraphs_pack_free(p);
            return NULL;
        }
        p->count = i + 1;
    }
    return p;
}

void texgraphs_pack_free(void* packed) {
    Packed* p = packed;
    if (!p) return;
    for (int i = 0; i < p->count; i++) free(p->items[i].tree);
    free(p->items);
    free(p);
}

void texgraphs_unpack(Scene* s, const void* packed) {
    const Packed* p = packed;
    texgraphs_free(s);
    for (int i = 0; p && i < p->count; i++) {
        NodeTree* t = malloc(sizeof *t);
        if (!t) break;
        nodetree_unpack(p->items[i].tree, t);
        const TexGraph* g = &p->items[i];
        if (!texgraph_append_loaded(s, g->name, g->size, g->seed, g->format, t)) {
            free(t);
            break;
        }
        snprintf(s->tex_graphs->items[i].folder, sizeof s->tex_graphs->items[i].folder, "%s", g->folder);
        s->tex_graphs->items[i].view_size = g->view_size;
    }
    if (p && s->tex_graphs) s->tex_graphs->active = p->active < s->tex_graphs->count ? p->active : s->tex_graphs->count - 1;
}

// ======================================================================================================================
// Live images: an output used by Image Texture nodes without exporting ("texgraph:<graph>/<output>")
// ======================================================================================================================

static Scene* g_live_scene;
static TexGraphGpuRefreshFn g_gpu_refresh;
static TexGraphGpuEvalFn g_gpu_eval;

void texgraph_live_set_gpu(TexGraphGpuRefreshFn refresh, TexGraphGpuEvalFn eval) {
    g_gpu_refresh = refresh;
    g_gpu_eval = eval;
}
Scene* texgraph_live_scene(void) { return g_live_scene; }

void texgraph_output_id(const NodeTree* t, int node, char* out, size_t cap) {
    const Node* n = &t->nodes[node];
    snprintf(out, cap, "%s", n->label[0] ? n->label : texgraph_usage_id((int)(n->in[1][0] + 0.5f)));
    clean(out);
}

void texgraph_image_key(const char* graph, const char* output, char* out, size_t cap) {
    snprintf(out, cap, "%s%s/%s", TEXG_KEY_PREFIX, graph, output);
}

bool texgraph_is_key(const char* key) { return key && strncmp(key, TEXG_KEY_PREFIX, strlen(TEXG_KEY_PREFIX)) == 0; }

bool texgraph_parse_key(const char* key, char* graph, size_t gcap, char* output, size_t ocap) {
    if (!texgraph_is_key(key)) return false;
    const char* k = key + strlen(TEXG_KEY_PREFIX);
    const char* sl = strrchr(k, '/'); // the output's id has no '/' (clean), the graph's name may
    if (!sl || sl == k || !sl[1]) return false;
    snprintf(graph, gcap, "%.*s", (int)(sl - k), k);
    snprintf(output, ocap, "%s", sl + 1);
    return true;
}

int texgraph_output_find(const NodeTree* t, const char* output) {
    for (int i = 0; t && i < t->node_count; i++) {
        if (t->nodes[i].type != TEXG_NODE_OUTPUT) continue;
        char id[128];
        texgraph_output_id(t, i, id, sizeof id);
        if (strcmp(id, output) == 0) return i;
    }
    return -1;
}

int texgraph_key_usage(const Scene* s, const char* key) {
    char g[TEXG_NAME_LEN + 8], o[128];
    if (!texgraph_parse_key(key, g, sizeof g, o, sizeof o)) return -1;
    int gi = texgraph_find(s, g);
    if (gi < 0) return -1;
    const NodeTree* t = s->tex_graphs->items[gi].tree;
    int n = texgraph_output_find(t, o);
    return n < 0 ? -1 : (int)(t->nodes[n].in[1][0] + 0.5f);
}

// --- Evaluation of one output into RGBA16 (any thread: reads only the tree it is given) -----------------------------
// An output's image as the cache's providers give it: RGBA16 top row first (im freed)
static uint16_t* rgba16_of(TexImage* in, int* w, int* h, char* err, size_t cap) {
    TexImage im = *in;
    size_t px = (size_t)im.width * im.height;
    uint16_t* rgba = malloc(px * 4 * sizeof(uint16_t));
    if (!rgba) {
        teximage_free(&im);
        snprintf(err, cap, "%s", TR("Memória insuficiente."));
        return NULL;
    }
    for (int y = 0; y < im.height; y++) // texgen: bottom row first; the cache's providers: top row first
        for (int x = 0; x < im.width; x++) {
            float c[4];
            texel(&im, (size_t)(im.height - 1 - y) * im.width + x, c);
            uint16_t* d = rgba + ((size_t)y * im.width + x) * 4;
            for (int k = 0; k < 4; k++) {
                float v = c[k] < 0 ? 0 : c[k] > 1 ? 1 : c[k];
                d[k] = (uint16_t)(v * 65535.0f + 0.5f);
            }
        }
    *w = im.width;
    *h = im.height;
    teximage_free(&im);
    return rgba;
}

static uint16_t* eval_rgba16(const NodeTree* t, int node, const TexGraphCtx* ctx, int* w, int* h, char* err, size_t cap) {
    TexImage im;
    if (!texgraph_eval_node(t, node, ctx, &im, err, cap)) return NULL;
    return rgba16_of(&im, w, h, err, cap);
}

// --- What each cached output was made of ----------------------------------------------------------------------------
static bool g_live_async;   // the program: evaluations off the main thread; tests and renders: inline
static bool g_live_full;    // inline at the graphs' full size (texgraph_live_sync), else their viewport size
typedef struct LiveMade {
    char key[TL_IMAGE_PATH_LEN];
    uint64_t hash; // live_hash_of at the size it was made, 0: a placeholder to make again
} LiveMade;
#define LIVE_MADE_MAX 256
static LiveMade g_made[LIVE_MADE_MAX];
static int g_made_n;

static LiveMade* made_of(const char* key, bool add) {
    for (int i = 0; i < g_made_n; i++)
        if (strcmp(g_made[i].key, key) == 0) return &g_made[i];
    if (!add) return NULL;
    LiveMade* m = &g_made[g_made_n < LIVE_MADE_MAX ? g_made_n++ : LIVE_MADE_MAX - 1];
    snprintf(m->key, sizeof m->key, "%s", key);
    m->hash = 0;
    return m;
}

// The size an evaluation uses: the graph's (renders, exports, inline) or its viewport size (interactive)
static int live_size(const TexGraph* g, bool full) {
    int v = g->view_size == 0 ? TEXG_VIEW_AUTO : g->view_size; // 0: automatic; -1: the graph's size
    if (full || v < 0 || v >= g->size) return g->size;
    return v;
}

static uint64_t live_hash_of(const TexGraph* g, int size) {
    uint64_t h = texgraph_hash(g->tree) ^ ((uint64_t)(uint32_t)size << 32) ^ (uint64_t)(uint32_t)g->seed * 0x9E3779B97F4A7C15ull;
    return h ? h : 1;
}

// The image cache's provider (16 bits): the output at the graph's size and seed, RGBA16 top row first (straight alpha,
// like a 16-bit PNG; the node's color space says how to read it: sRGB for color outputs, Non-Color for the data maps).
// In the program a first request gets a small stand-in at once and the full image comes from the background job.
static uint16_t* live_provider(const char* key, int* w, int* h, char* err, size_t cap) {
    char gname[TEXG_NAME_LEN + 8], out_id[128];
    Scene* s = g_live_scene;
    int gi = s && texgraph_parse_key(key, gname, sizeof gname, out_id, sizeof out_id) ? texgraph_find(s, gname) : -1;
    TexGraph* g = texgraph_at(s, gi);
    int node = g ? texgraph_output_find(g->tree, out_id) : -1;
    if (node < 0) {
        snprintf(err, cap, "%s", TR("Saída do grafo de texturas não encontrada."));
        return NULL;
    }
    bool stand_in = g_live_async && !g_live_full;
    if (g_gpu_eval) { // on the GPU at the size it shows (no stand-in: it is quick); the GPU keeps the packed texels
        int gsize = live_size(g, g_live_full || !g_live_async);
        TexImage gim;
        if (g_gpu_eval(s, gi, node, gsize, &gim, err, cap)) {
            uint16_t* px = rgba16_of(&gim, w, h, err, cap);
            made_of(key, true)->hash = px ? live_hash_of(g, gsize) : 0;
            return px;
        }
    }
    int size = stand_in ? (g->size < 128 ? g->size : 128) : live_size(g, g_live_full || !g_live_async);
    TexGraphCtx ctx = { size, size, NULL, (unsigned)g->seed };
    uint16_t* px = eval_rgba16(g->tree, node, &ctx, w, h, err, cap);
    LiveMade* m = made_of(key, true);
    m->hash = px && !stand_in ? live_hash_of(g, size) : 0;
    return px;
}

void texgraph_live_install(Scene* s) {
    static bool installed;
    if (!installed) image_set_key16_provider(TEXG_KEY_PREFIX, live_provider);
    installed = true;
    g_live_scene = s;
}

void texgraph_live_set_async(bool on) { g_live_async = on; }

// --- The background job: one output at a time, on threads of its own -----------------------------------------------
typedef struct LiveJob {
    void* packed;   // the tree as it was (nodetree_pack: only the nodes in use), unpacked on the job's thread
    NodeTree* tree;
    int node;
    TexGraphCtx ctx;
    char key[TL_IMAGE_PATH_LEN];
    uint64_t hash;
    uint16_t* out;
    uint32_t *texels, *tex16; // made from out on the job's thread: the main thread only swaps pointers
    bool alpha;
    int w, h;
    char err[256];
    volatile int32_t done;
    TlThread* th;
} LiveJob;
static LiveJob* g_job;

static int live_job_run(void* arg) {
    LiveJob* j = arg;
    j->tree = malloc(sizeof *j->tree);
    if (!j->tree) {
        tl_atomic_store(&j->done, 1);
        return 0;
    }
    nodetree_unpack(j->packed, j->tree);
    int n = tl_cpu_count() - 2; // the main thread and the GPU's driver keep a core each
    texgen_private_threads(n < 1 ? 1 : n);
    tl_thread_set_low_priority(true);
    j->out = eval_rgba16(j->tree, j->node, &j->ctx, &j->w, &j->h, j->err, sizeof j->err);
    if (j->out) {
        image_texels_from_rgba16(j->out, j->w, j->h, false, &j->texels, &j->tex16, &j->alpha);
        free(j->out);
        j->out = NULL;
    }
    tl_atomic_store(&j->done, 1);
    return 0;
}

// A finished job's image into the cache (wait: until it finishes); true when one was put
static bool live_job_collect(bool wait) {
    if (!g_job || (!wait && !tl_atomic_load(&g_job->done))) return false;
    tl_thread_join(g_job->th);
    bool put = false;
    if (g_job->texels && image_cache_peek(g_job->key)) {
        image_cache_put_ready(g_job->key, g_job->w, g_job->h, g_job->texels, g_job->tex16, g_job->alpha);
        made_of(g_job->key, true)->hash = g_job->hash;
        put = true;
    } else {
        free(g_job->texels);
        free(g_job->tex16);
    }
    free(g_job->tree);
    free(g_job->packed);
    free(g_job);
    g_job = NULL;
    return put;
}

static bool live_job_start(TexGraph* g, int node, const char* key, int size, uint64_t hash) {
    LiveJob* j = calloc(1, sizeof *j);
    void* t = j ? nodetree_pack(g->tree) : NULL; // a few KB on the main thread, not the whole fixed-size tree
    if (!t) {
        free(j);
        return false;
    }
    j->packed = t, j->node = node, j->hash = hash;
    j->ctx = (TexGraphCtx){ size, size, NULL, (unsigned)g->seed };
    snprintf(j->key, sizeof j->key, "%s", key);
    j->th = tl_thread_start(live_job_run, j);
    if (!j->th) {
        free(t);
        free(j);
        return false;
    }
    g_job = j;
    return true;
}

// The GPU's way for one graph: its stale cached outputs evaluated there at the size they show. Returns how many, -1 when
// the GPU did not (the CPU's way then).
static int gpu_update(Scene* s, int gi, bool full) {
    TexGraph* g = &s->tex_graphs->items[gi];
    int nodes[32], n = 0, size = live_size(g, full);
    uint64_t want = live_hash_of(g, size);
    char keys[32][TL_IMAGE_PATH_LEN];
    for (int k = 0; g->tree && k < g->tree->node_count && n < 32; k++) {
        if (g->tree->nodes[k].type != TEXG_NODE_OUTPUT) continue;
        char id[128];
        texgraph_output_id(g->tree, k, id, sizeof id);
        texgraph_image_key(g->name, id, keys[n], sizeof keys[n]);
        if (!image_cache_peek(keys[n])) continue;
        LiveMade* m = made_of(keys[n], false);
        if (m && m->hash == want) continue;
        nodes[n++] = k;
    }
    if (!n) return 0;
    if (!g_gpu_refresh(s, gi, nodes, n, size)) return -1;
    for (int k = 0; k < n; k++) made_of(keys[k], true)->hash = want;
    return n;
}

// Every cached output whose image is stale: made again inline (full: at the graphs' size), or the first one handed to
// the background job. Returns how many were made or started.
static int live_update(Scene* s, bool inline_now, bool full) {
    int n = 0;
    for (int i = 0; i < texgraph_count(s); i++) {
        TexGraph* g = &s->tex_graphs->items[i];
        if (g_gpu_refresh) { // the GPU makes the graph's stale outputs (none left for the CPU's job)
            int r = gpu_update(s, i, full);
            if (r >= 0) {
                n += r;
                continue;
            }
        }
        for (int k = 0; g->tree && k < g->tree->node_count; k++) {
            if (g->tree->nodes[k].type != TEXG_NODE_OUTPUT) continue;
            char id[128], key[TL_IMAGE_PATH_LEN];
            texgraph_output_id(g->tree, k, id, sizeof id);
            texgraph_image_key(g->name, id, key, sizeof key);
            if (!image_cache_peek(key)) continue; // nothing asked for it: not evaluated
            int size = live_size(g, full);
            uint64_t want = live_hash_of(g, size);
            LiveMade* m = made_of(key, false);
            if (m && m->hash == want) continue;
            if (g_job && strcmp(g_job->key, key) == 0 && g_job->hash == want) continue; // already on its way
            if (inline_now) {
                bool was = g_live_full;
                g_live_full = full;
                image_cache_reload(key); // the provider records what it made
                g_live_full = was;
                n++;
            } else if (!g_job && live_job_start(g, k, key, size, want)) {
                return n + 1;
            }
        }
    }
    return n;
}

int texgraph_live_refresh(Scene* s) {
    int n = live_job_collect(false) ? 1 : 0;
    if (!g_live_async) return n + live_update(s, true, true);
    return n + live_update(s, false, false);
}

int texgraph_live_sync(Scene* s) {
    live_job_collect(true);
    return live_update(s, true, true);
}

bool texgraph_live_busy(void) { return g_job != NULL; }

void texgraph_live_shutdown(void) { live_job_collect(true); }

// The node images, the image list and the animation paths that name a graph follow its new name
static void retarget_keys(Scene* s, const char* from, const char* to) {
    char pf[TEXG_NAME_LEN + 16], pt[TEXG_NAME_LEN + 16];
    snprintf(pf, sizeof pf, "%s%s/", TEXG_KEY_PREFIX, from);
    snprintf(pt, sizeof pt, "%s%s/", TEXG_KEY_PREFIX, to);
    size_t lf = strlen(pf);
    char tmp[TL_IMAGE_PATH_LEN];
    for (int m = -1; m < s->material_count; m++) {
        NodeTree* t = m < 0 ? s->world.tree : s->materials[m].tree;
        for (int i = 0; t && i < t->node_count; i++) {
            char* im = t->nodes[i].image;
            if (strncmp(im, pf, lf) != 0) continue;
            snprintf(tmp, sizeof tmp, "%s%s", pt, im + lf);
            snprintf(im, TL_IMAGE_PATH_LEN, "%s", tmp);
        }
    }
    for (int i = 0; i < s->image_count; i++) {
        char* p = s->images[i].path;
        if (strncmp(p, pf, lf) != 0) continue;
        snprintf(tmp, sizeof tmp, "%s%s", pt, p + lf);
        snprintf(p, TL_IMAGE_PATH_LEN, "%s", tmp);
    }
}

// ======================================================================================================================
// Bake: the outputs into files (one image, or a looping image sequence), the nodes using them pointed at the files
// ======================================================================================================================

void texgraph_bake_default(const Scene* s, TexGraphBake* b) {
    memset(b, 0, sizeof *b);
    b->frame_start = s->frame_start;
    b->frame_end = s->frame_end;
    b->format = TEXG_FORMAT_PNG16;
    b->relink = true;
}

// The Image Texture nodes showing the live key take the image `index` instead
static int relink_key(Scene* s, const char* key, int index) {
    int n = 0;
    for (int m = -1; m < s->material_count; m++) {
        NodeTree* t = m < 0 ? s->world.tree : s->materials[m].tree;
        for (int i = 0; t && i < t->node_count; i++)
            if (t->nodes[i].type == NODE_TEX_IMAGE && strcmp(t->nodes[i].image, key) == 0) {
                imagelib_assign(s, &t->nodes[i], index);
                n++;
            }
    }
    return n;
}

static void eval_frame(Scene* s, int f) {
    s->frame_current = f;
    anim_evaluate_scene(s, (float)f);
    anim_evaluate_scene(s, (float)f); // the drivers read the values their sources settled on
}

bool texgraph_bake(Scene* s, int index, const TexGraphBake* b, TexGraphBakeResult* r, char* err, size_t cap) {
    memset(r, 0, sizeof *r);
    TexGraph* g = texgraph_at(s, index);
    if (!g || !b->folder || !b->folder[0]) {
        snprintf(err, cap, "%s", TR("Escolha a pasta do bake."));
        return false;
    }
    int f0 = b->animated ? b->frame_start : s->frame_current, f1 = b->animated ? b->frame_end : s->frame_current;
    if (f1 < f0) {
        snprintf(err, cap, "%s", TR("O quadro final vem antes do inicial."));
        return false;
    }
    int saved = s->frame_current;
    TexGraphCtx ctx = { g->size, g->size, NULL, (unsigned)g->seed };
    bool exr = b->format == TEXG_FORMAT_EXR16 || b->format == TEXG_FORMAT_EXR32;
    bool ok = true;
    char suffix[16] = "";
    for (int f = f0; f <= f1 && ok; f++) {
        if (b->animated) {
            eval_frame(s, f);
            snprintf(suffix, sizeof suffix, ".%04d", f - f0 + 1);
        }
        g_export_suffix = suffix;
        int files = 0;
        ok = texgraph_export(g->tree, g->name, &ctx, b->folder, b->format, &files, err, cap);
        g_export_suffix = "";
        r->files += files;
        r->frames++;
        task_step((float)(f - f0 + 1) / (float)(f1 - f0 + 1));
        if (ok && task_cancelled()) {
            snprintf(err, cap, "%s", TR("Bake cancelado."));
            ok = false;
        }
    }
    if (b->animated) eval_frame(s, saved);
    if (!ok || !b->relink) return ok;
    for (int i = 0; i < g->tree->node_count; i++) { // the nodes that showed the live outputs now show the files
        if (g->tree->nodes[i].type != TEXG_NODE_OUTPUT) continue;
        char id[128], key[TL_IMAGE_PATH_LEN], name[256], path[1400];
        texgraph_output_id(g->tree, i, id, sizeof id);
        texgraph_image_key(g->name, id, key, sizeof key);
        texgraph_output_name(g->tree, i, g->name, name, sizeof name);
        snprintf(path, sizeof path, "%s/%s%s%s", b->folder, name, b->animated ? ".0001" : "", exr ? ".exr" : ".png");
        int usage = (int)(g->tree->nodes[i].in[1][0] + 0.5f);
        int cs = texgraph_usage_is_color(usage) ? IMAGE_COLORSPACE_SRGB : IMAGE_COLORSPACE_NONCOLOR;
        int k = b->animated ? imagelib_open_media(s, path, cs) : imagelib_add(s, path, NULL, cs);
        if (k < 0) continue;
        image_cache_reload(path);
        if (b->animated) { // an image sequence that loops: frame 1 on the bake's first frame, then again and again
            if (imagelib_source(&s->images[k]) != IMAGE_SOURCE_SEQUENCE) imagelib_set_source(s, k, IMAGE_SOURCE_SEQUENCE);
            s->images[k].user.frames = f1 - f0 + 1;
            s->images[k].user.start = f0;
            s->images[k].user.offset = 0;
            s->images[k].user.cyclic = true;
            s->images[k].user.auto_refresh = true;
        }
        r->relinked += relink_key(s, key, k);
    }
    imagelib_sync(s);
    return true;
}

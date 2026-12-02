// Material layers over a node tree (material_layers.h).
#include "material_layers.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "i18n.h"
#include "node_layout.h"

static const char* const MASK_NAMES[MATMASK_COUNT] = {
    N_("Sem máscara"), N_("Ruído"), N_("Manchas"), N_("Imagem"), N_("Virado para cima"), N_("Por altura"),
    N_("Pelo ângulo da vista"), N_("Atributo de cor"), N_("Personalizada"),
};
static const char* const MASK_TIPS[MATMASK_COUNT] = {
    N_("A camada inteira, só com a opacidade"),
    N_("Nuvens de ruído: manchas, sujeira, desgaste"),
    N_("Manchas redondas (Voronoi): ferrugem, musgo, respingos"),
    N_("Uma imagem pintada (Não-cor): branco mostra a camada"),
    N_("Onde a superfície está virada para cima: neve, poeira, musgo por cima"),
    N_("De baixo para cima no objeto: sujeira embaixo, marca de água"),
    N_("Pelo ângulo da vista: as bordas vistas de lado (brilho, verniz, contorno)"),
    N_("Um atributo de cor pintado no Vertex Paint"),
    N_("Outros nodes ligados ao Fator: edite no Editor de shader"),
};

const char* matlayer_mask_name(int k) { return k >= 0 && k < MATMASK_COUNT ? MASK_NAMES[k] : ""; }
const char* matlayer_mask_tip(int k) { return k >= 0 && k < MATMASK_COUNT ? MASK_TIPS[k] : ""; }

// The node (and its output) linked to an input, -1
static int src_of(const NodeTree* t, int node, int sock, int* from_sock) {
    int l = node >= 0 ? nodetree_input_link(t, node, sock) : -1;
    if (from_sock) *from_sock = l >= 0 ? t->links[l].from_sock : 0;
    return l >= 0 ? t->links[l].from : -1;
}

static int material_output(const NodeTree* t) {
    int o = nodetree_output_node(t);
    return o >= 0 && t->nodes[o].type == NODE_OUTPUT_MATERIAL ? o : -1;
}

static void read_mask(const NodeTree* t, MatLayer* l) {
    int m = l->mix;
    l->mask = MATMASK_NONE;
    l->mask_src = l->mask_ramp = l->mask_mul = -1;
    l->opacity = t->nodes[m].in[0][0];
    int x = src_of(t, m, 0, NULL);
    if (x < 0) return;
    l->mask = MATMASK_CUSTOM;
    l->opacity = 1.0f;
    const Node* n = &t->nodes[x];
    if (n->type == NODE_MATH && n->prop[0] == MATH_MULTIPLY && nodetree_input_link(t, x, 1) < 0) {
        l->mask_mul = x;
        l->opacity = n->in[1][0];
        x = src_of(t, x, 0, NULL);
        if (x < 0) return;
    }
    if (t->nodes[x].type == NODE_COLOR_RAMP) {
        l->mask_ramp = x;
        x = src_of(t, x, 0, NULL);
        if (x < 0) return;
    }
    int kind = MATMASK_CUSTOM;
    switch (t->nodes[x].type) {
    case NODE_TEX_NOISE: kind = MATMASK_NOISE; break;
    case NODE_TEX_VORONOI: kind = MATMASK_SPOTS; break;
    case NODE_TEX_IMAGE: kind = MATMASK_IMAGE; break;
    case NODE_LAYER_WEIGHT: kind = MATMASK_FACING; break;
    case NODE_COLOR_ATTRIBUTE: kind = MATMASK_VERTEX; break;
    case NODE_SEPARATE_XYZ: {
        int y = src_of(t, x, 0, NULL);
        if (y >= 0 && t->nodes[y].type == NODE_GEOMETRY) kind = MATMASK_TOP;
        else if (y >= 0 && t->nodes[y].type == NODE_TEX_COORD) kind = MATMASK_HEIGHT;
        break;
    }
    default: break;
    }
    if (kind != MATMASK_CUSTOM && l->mask_ramp >= 0) {
        l->mask = kind;
        l->mask_src = x;
    }
}

int matlayer_list(const NodeTree* t, MatLayer* out, int cap) {
    int o = material_output(t);
    if (o < 0 || cap <= 0) return 0;
    MatLayer top[MATLAYER_MAX];
    int n = 0, cur = src_of(t, o, 0, NULL);
    while (cur >= 0 && t->nodes[cur].type == NODE_MIX_SHADER && n < MATLAYER_MAX - 1 && n < cap - 1) {
        MatLayer* l = &top[n++];
        memset(l, 0, sizeof *l);
        l->mix = cur;
        l->shader = src_of(t, cur, 2, NULL);
        read_mask(t, l);
        cur = src_of(t, cur, 1, NULL);
    }
    if (cur < 0 && n == 0) return 0;
    memset(&out[0], 0, sizeof out[0]);
    out[0].mix = -1;
    out[0].shader = cur;
    out[0].mask = MATMASK_NONE;
    out[0].mask_src = out[0].mask_ramp = out[0].mask_mul = -1;
    out[0].opacity = 1.0f;
    for (int i = 0; i < n; i++) out[1 + i] = top[n - 1 - i];
    return n + 1;
}

const char* matlayer_name(const NodeTree* t, const MatLayer* l, bool* is_msgid) {
    *is_msgid = false;
    if (l->mix >= 0 && t->nodes[l->mix].label[0]) return t->nodes[l->mix].label;
    if (l->shader < 0) return NULL;
    if (t->nodes[l->shader].label[0]) return t->nodes[l->shader].label;
    const NodeDef* d = node_def(t->nodes[l->shader].type);
    *is_msgid = true;
    return d ? d->label : NULL;
}

// --- Subtrees -----------------------------------------------------------------------------------------------------

static int upstream(const NodeTree* t, int node, bool* in) {
    int stack[NT_MAX_NODES], sp = 0, count = 0;
    stack[sp++] = node;
    in[node] = true;
    count++;
    while (sp) {
        int n = stack[--sp];
        for (int i = 0; i < t->link_count; i++)
            if (t->links[i].to == n && !in[t->links[i].from]) {
                in[t->links[i].from] = true;
                count++;
                stack[sp++] = t->links[i].from;
            }
    }
    return count;
}

int nodetree_copy_subtree(NodeTree* t, const NodeTree* src, int node, float dx, float dy, int* map) {
    if (node < 0 || node >= src->node_count) return -1;
    bool in[NT_MAX_NODES] = { 0 };
    int count = upstream(src, node, in), links = 0;
    for (int i = 0; i < src->link_count; i++) links += in[src->links[i].from] && in[src->links[i].to];
    if (t->node_count + count > NT_MAX_NODES || t->link_count + links > NT_MAX_LINKS) return -1;
    for (int i = 0; i < src->node_count; i++) {
        map[i] = -1;
        if (!in[i]) continue;
        Node* n = &t->nodes[t->node_count];
        *n = src->nodes[i];
        n->x += dx;
        n->y += dy;
        n->selected = false;
        map[i] = t->node_count++;
    }
    for (int i = 0; i < src->link_count; i++) {
        NodeLink l = src->links[i];
        if (!in[l.from] || !in[l.to]) continue;
        l.from = (int16_t)map[l.from];
        l.to = (int16_t)map[l.to];
        t->links[t->link_count++] = l;
    }
    return map[node];
}

void nodetree_remove_marked(NodeTree* t, const bool* remove) {
    for (int i = t->node_count - 1; i >= 0; i--)
        if (remove[i]) nodetree_remove_node(t, i);
}

// Marks the nodes whose every output link goes to marked nodes (and that have links), until nothing changes
static void mark_orphans(const NodeTree* t, bool* mark) {
    for (bool changed = true; changed;) {
        changed = false;
        for (int j = 0; j < t->node_count; j++) {
            if (mark[j]) continue;
            int outs = 0, to_marked = 0;
            for (int i = 0; i < t->link_count; i++)
                if (t->links[i].from == j) {
                    outs++;
                    to_marked += mark[t->links[i].to];
                }
            if (outs > 0 && outs == to_marked) {
                mark[j] = true;
                changed = true;
            }
        }
    }
}

void nodetree_mark_unused_subtree(const NodeTree* t, int n, bool* mark) {
    if (n < 0 || n >= t->node_count) return;
    mark[n] = true;
    mark_orphans(t, mark);
}

// The new nodes (index >= first) laid out among themselves (node_layout.h), the selection kept
static void arrange_from(NodeTree* t, int first) {
    static NodeLayoutSizes s; // large: not on the stack
    bool sel[NT_MAX_NODES];
    int count = 0;
    for (int i = 0; i < t->node_count; i++) {
        sel[i] = t->nodes[i].selected;
        t->nodes[i].selected = i >= first;
        count += i >= first;
        const NodeDef* d = node_def(t->nodes[i].type);
        int rows = 0;
        for (int k = 0; d && k < d->nin; k++) rows += d->in[k].panel == 0 && node_input_available(&t->nodes[i], k);
        for (int k = 0; d && k < d->nout; k++) rows += node_output_available(&t->nodes[i], k);
        rows += d ? d->nprops + d->npanels : 0;
        if (t->nodes[i].type == NODE_COLOR_RAMP) rows += 4;
        s.w[i] = d ? d->width : 140.0f;
        s.h[i] = 30.0f + 22.0f * (float)rows;
        s.top[i] = 0.0f;
    }
    if (count > 1) node_layout_arrange(t, &s, true);
    for (int i = 0; i < t->node_count; i++) t->nodes[i].selected = sel[i];
}

// --- Editing --------------------------------------------------------------------------------------------------------

// s becomes the top layer: over the current Surface through a new Mix Shader (or the base when there's none)
static int push_layer(NodeTree* t, int o, int s, int first_new) {
    int from_sock, top = src_of(t, o, 0, &from_sock);
    if (top < 0) {
        nodetree_link(t, s, 0, o, 0);
        arrange_from(t, first_new);
        return 0;
    }
    Node* on = &t->nodes[o];
    int mix = nodetree_add_node(t, NODE_MIX_SHADER, on->x, on->y);
    if (mix < 0) return -1;
    t->nodes[o].x += 200.0f; // the output steps right, the new mix takes its place
    t->nodes[mix].in[0][0] = 1.0f;
    nodetree_link(t, top, from_sock, mix, 1);
    nodetree_link(t, s, 0, mix, 2);
    nodetree_link(t, mix, 0, o, 0);
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    // the shader (and what came with it) above the stack, left of the new mix
    float min_x = 1e9f, max_y = -1e9f;
    for (int i = 0; i < first_new; i++)
        if (t->nodes[i].y > max_y) max_y = t->nodes[i].y;
    for (int i = first_new; i < t->node_count; i++)
        if (i != mix && t->nodes[i].x < min_x) min_x = t->nodes[i].x;
    float dy = (max_y > -1e9f ? max_y + 260.0f : 300.0f) - t->nodes[s].y, dx = t->nodes[mix].x - 260.0f - t->nodes[s].x;
    for (int i = first_new; i < t->node_count; i++)
        if (i != mix) {
            t->nodes[i].x += dx;
            t->nodes[i].y += dy;
        }
    (void)min_x;
    return n - 1;
}

int matlayer_add(NodeTree* t, int shader_type) {
    int o = material_output(t);
    if (o < 0 || t->node_count + 2 > NT_MAX_NODES) return -1;
    int first = t->node_count;
    int s = nodetree_add_node(t, shader_type, t->nodes[o].x - 300.0f, t->nodes[o].y + 300.0f);
    if (s < 0) return -1;
    return push_layer(t, o, s, first);
}

int matlayer_add_tree(NodeTree* t, const NodeTree* src) {
    int o = material_output(t), so = material_output(src);
    int sh = so >= 0 ? src_of(src, so, 0, NULL) : -1;
    if (o < 0 || sh < 0 || t->node_count + 1 >= NT_MAX_NODES) return -1;
    int first = t->node_count, map[NT_MAX_NODES];
    int s = nodetree_copy_subtree(t, src, sh, 0.0f, 0.0f, map);
    if (s < 0) return -1;
    int r = push_layer(t, o, s, first);
    if (r < 0) { // no room for the mix: the copy goes again
        bool rm[NT_MAX_NODES] = { 0 };
        for (int i = first; i < t->node_count; i++) rm[i] = true;
        nodetree_remove_marked(t, rm);
    }
    return r;
}

// Every link from node `from` now comes from (nf, nf_sock); with nf -1 those links go
static void relink_outputs(NodeTree* t, int from, int nf, int nf_sock) {
    for (int i = t->link_count - 1; i >= 0; i--) {
        if (t->links[i].from != from) continue;
        if (nf < 0) {
            nodetree_remove_link(t, i);
        } else {
            t->links[i].from = (int16_t)nf;
            t->links[i].from_sock = (int16_t)nf_sock;
        }
    }
}

bool matlayer_remove(NodeTree* t, int layer) {
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    if (n < 2 || layer < 0 || layer >= n) return false;
    bool mark[NT_MAX_NODES] = { 0 };
    if (layer >= 1) {
        int mix = ls[layer].mix, bs, below = src_of(t, mix, 1, &bs);
        relink_outputs(t, mix, below, bs);
        nodetree_unlink_input(t, mix, 1);
        mark[mix] = true;
    } else { // the base goes: the first layer's shader takes its place
        int mix = ls[1].mix, ss, sh = src_of(t, mix, 2, &ss);
        relink_outputs(t, mix, sh, ss);
        nodetree_unlink_input(t, mix, 2);
        mark[mix] = true;
    }
    mark_orphans(t, mark);
    nodetree_remove_marked(t, mark);
    return true;
}

// Swaps what feeds input sa of a and input sb of b (links or values)
static void swap_input(NodeTree* t, int a, int sa, int b, int sb) {
    int fa_s, fb_s, fa = src_of(t, a, sa, &fa_s), fb = src_of(t, b, sb, &fb_s);
    float va[4], vb[4];
    memcpy(va, t->nodes[a].in[sa], sizeof va);
    memcpy(vb, t->nodes[b].in[sb], sizeof vb);
    nodetree_unlink_input(t, a, sa);
    nodetree_unlink_input(t, b, sb);
    memcpy(t->nodes[a].in[sa], vb, sizeof vb);
    memcpy(t->nodes[b].in[sb], va, sizeof va);
    if (fb >= 0) nodetree_link(t, fb, fb_s, a, sa);
    if (fa >= 0) nodetree_link(t, fa, fa_s, b, sb);
}

bool matlayer_move(NodeTree* t, int layer, int dir) {
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX), other = layer + (dir > 0 ? 1 : -1);
    if (layer < 0 || layer >= n || other < 0 || other >= n) return false;
    int lo = layer < other ? layer : other, hi = layer < other ? other : layer;
    if (lo == 0) { // the base and the first layer trade shaders
        int mix = ls[hi].mix, bs, ss, base = src_of(t, mix, 1, &bs), sh = src_of(t, mix, 2, &ss);
        nodetree_unlink_input(t, mix, 1);
        nodetree_unlink_input(t, mix, 2);
        if (sh >= 0) nodetree_link(t, sh, ss, mix, 1);
        if (base >= 0) nodetree_link(t, base, bs, mix, 2);
        return true;
    }
    int a = ls[lo].mix, b = ls[hi].mix;
    swap_input(t, a, 2, b, 2); // the shaders
    swap_input(t, a, 0, b, 0); // the masks and opacities
    char la[NODE_LABEL_LEN];
    memcpy(la, t->nodes[a].label, sizeof la);
    memcpy(t->nodes[a].label, t->nodes[b].label, sizeof la);
    memcpy(t->nodes[b].label, la, sizeof la);
    return true;
}

static void ramp_shape(Node* r, float thr, float soft, bool invert) {
    float a = thr - soft * 0.5f, b = thr + soft * 0.5f;
    a = a < 0.0f ? 0.0f : a > 1.0f ? 1.0f : a;
    b = b < 0.0f ? 0.0f : b > 1.0f ? 1.0f : b;
    if (b <= a) {
        if (a >= 1.0f) a = 0.999f;
        b = a + 0.001f;
    }
    float ca = invert ? 1.0f : 0.0f, cb = invert ? 0.0f : 1.0f;
    r->ramp_count = 2;
    float s0[5] = { a, ca, ca, ca, 1.0f }, s1[5] = { b, cb, cb, cb, 1.0f };
    memcpy(r->ramp[0], s0, sizeof s0);
    memcpy(r->ramp[1], s1, sizeof s1);
    r->prop[0] = RAMP_LINEAR;
}

bool matlayer_set_mask(NodeTree* t, int layer, int kind) {
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    if (layer < 1 || layer >= n || kind < 0 || kind >= MATMASK_CUSTOM) return false;
    MatLayer l = ls[layer];
    if (l.mask == kind) return true;
    float opacity = l.opacity;
    int mix = l.mix;
    // the old mask: the recognized nodes go (a custom one is only unlinked: its nodes are the user's)
    if (l.mask != MATMASK_NONE) {
        bool mark[NT_MAX_NODES] = { 0 };
        int head = src_of(t, mix, 0, NULL);
        nodetree_unlink_input(t, mix, 0);
        if (l.mask != MATMASK_CUSTOM && head >= 0) {
            mark[head] = true;
            for (int i = 0; i < t->link_count; i++) // the head fed only this Fac: anything else keeps it
                if (t->links[i].from == head) mark[head] = false;
            if (mark[head]) mark_orphans(t, mark);
            nodetree_remove_marked(t, mark);
        }
        n = matlayer_list(t, ls, MATLAYER_MAX);
        if (layer >= n) return false;
        mix = ls[layer].mix;
    }
    if (kind == MATMASK_NONE) {
        t->nodes[mix].in[0][0] = opacity;
        return true;
    }
    if (t->node_count + 4 > NT_MAX_NODES) return false;
    int first = t->node_count;
    float x = t->nodes[mix].x - 700.0f, y = t->nodes[mix].y + 220.0f;
    int src = -1, out = 0;
    float thr = 0.5f, soft = 0.2f;
    bool inv = false;
    switch (kind) {
    case MATMASK_NOISE:
        src = nodetree_add_node(t, NODE_TEX_NOISE, x, y);
        if (src >= 0) {
            t->nodes[src].in[2][0] = 4.0f; // Scale
            t->nodes[src].in[3][0] = 6.0f; // Detail
        }
        break;
    case MATMASK_SPOTS:
        src = nodetree_add_node(t, NODE_TEX_VORONOI, x, y);
        if (src >= 0) {
            t->nodes[src].prop[0] = VORONOI_F1;
            int sc = -1;
            const NodeDef* d = node_def(NODE_TEX_VORONOI);
            for (int i = 0; i < d->nin; i++)
                if (!strcmp(d->in[i].name, "Scale")) sc = i;
            if (sc >= 0) t->nodes[src].in[sc][0] = 6.0f;
        }
        thr = 0.3f, inv = true; // near a cell's center: the spot
        break;
    case MATMASK_IMAGE:
        src = nodetree_add_node(t, NODE_TEX_IMAGE, x, y);
        if (src >= 0) t->nodes[src].prop[2] = IMAGE_COLORSPACE_NONCOLOR;
        soft = 1.0f;
        break;
    case MATMASK_TOP:
    case MATMASK_HEIGHT: {
        int feed = nodetree_add_node(t, kind == MATMASK_TOP ? NODE_GEOMETRY : NODE_TEX_COORD, x - 200.0f, y);
        src = feed >= 0 ? nodetree_add_node(t, NODE_SEPARATE_XYZ, x, y) : -1;
        if (src >= 0) nodetree_link(t, feed, kind == MATMASK_TOP ? 1 : 0, src, 0); // Normal / Generated
        out = 2; // Z
        if (kind == MATMASK_TOP) thr = 0.7f, soft = 0.2f;
        else thr = 0.25f, soft = 0.3f, inv = true; // the bottom
        break;
    }
    case MATMASK_FACING:
        src = nodetree_add_node(t, NODE_LAYER_WEIGHT, x, y);
        out = 1; // Facing: 0 facing the camera, 1 sideways
        thr = 0.6f, soft = 0.4f;
        break;
    case MATMASK_VERTEX:
        src = nodetree_add_node(t, NODE_COLOR_ATTRIBUTE, x, y);
        soft = 1.0f;
        break;
    default: break;
    }
    int ramp = src >= 0 ? nodetree_add_node(t, NODE_COLOR_RAMP, x + 220.0f, y) : -1;
    int mul = ramp >= 0 ? nodetree_add_node(t, NODE_MATH, x + 500.0f, y) : -1;
    if (mul < 0) {
        bool rm[NT_MAX_NODES] = { 0 };
        for (int i = first; i < t->node_count; i++) rm[i] = true;
        nodetree_remove_marked(t, rm);
        return false;
    }
    ramp_shape(&t->nodes[ramp], thr, soft, inv);
    t->nodes[mul].prop[0] = MATH_MULTIPLY;
    t->nodes[mul].in[1][0] = opacity;
    nodetree_link(t, src, out, ramp, 0);
    nodetree_link(t, ramp, 0, mul, 0);
    nodetree_link(t, mul, 0, mix, 0);
    arrange_from(t, first);
    return true;
}

void matlayer_set_opacity(NodeTree* t, int layer, float v) {
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    if (layer < 1 || layer >= n) return;
    v = v < 0.0f ? 0.0f : v > 1.0f ? 1.0f : v;
    const MatLayer* l = &ls[layer];
    if (l->mask_mul >= 0) {
        t->nodes[l->mask_mul].in[1][0] = v;
    } else if (l->mask == MATMASK_NONE) {
        t->nodes[l->mix].in[0][0] = v;
    } else { // a custom mask: a Multiply goes between it and the Fac
        int fs, f = src_of(t, l->mix, 0, &fs);
        int mul = nodetree_add_node(t, NODE_MATH, t->nodes[l->mix].x - 200.0f, t->nodes[l->mix].y + 160.0f);
        if (mul < 0 || f < 0) return;
        t->nodes[mul].prop[0] = MATH_MULTIPLY;
        t->nodes[mul].in[1][0] = v;
        nodetree_link(t, f, fs, mul, 0);
        nodetree_link(t, mul, 0, l->mix, 0);
    }
}

bool matlayer_mask_shape(const NodeTree* t, int layer, float* thr, float* soft, bool* invert) {
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    if (layer < 1 || layer >= n || ls[layer].mask_ramp < 0) return false;
    const Node* r = &t->nodes[ls[layer].mask_ramp];
    if (r->ramp_count < 1) return false;
    float a = r->ramp[0][0], b = r->ramp[r->ramp_count - 1][0];
    *thr = 0.5f * (a + b);
    *soft = b - a;
    *invert = r->ramp[0][1] > r->ramp[r->ramp_count - 1][1];
    return true;
}

void matlayer_set_mask_shape(NodeTree* t, int layer, float thr, float soft, bool invert) {
    MatLayer ls[MATLAYER_MAX];
    int n = matlayer_list(t, ls, MATLAYER_MAX);
    if (layer < 1 || layer >= n || ls[layer].mask_ramp < 0) return;
    ramp_shape(&t->nodes[ls[layer].mask_ramp], thr, soft, invert);
}

int matlayer_mask_scale_input(const NodeTree* t, const MatLayer* l) {
    if (l->mask_src < 0) return -1;
    int type = t->nodes[l->mask_src].type;
    if (type != NODE_TEX_NOISE && type != NODE_TEX_VORONOI) return -1;
    const NodeDef* d = node_def(type);
    for (int i = 0; d && i < d->nin; i++)
        if (!strcmp(d->in[i].name, "Scale")) return i;
    return -1;
}

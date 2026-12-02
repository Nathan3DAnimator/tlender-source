// Organizing the nodes of a graph: node_layout.h.
#include "node_layout.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// The rows of a node as node_editor.c draws them (title, then outputs, ..., inputs at the bottom).
#define NL_HEADER 24.0f
#define NL_ROW 22.0f
#define NL_DUMMY_H 12.0f   // a long link's waypoint: a thin slot in its column
#define NL_TIDY_GAP 20.0f  // the gap of Stack (and when aligning pushes nodes apart)
#define NL_MAX_V 2048      // nodes + waypoints
#define NL_MAX_E 4096

float node_layout_socket_y(const NodeTree* t, const NodeLayoutSizes* s, int node, int sock, bool output) {
    const Node* nd = &t->nodes[node];
    const NodeDef* d = node_def(nd->type);
    if (!d) return s->h[node] * 0.5f;
    if (output) {
        int k = 0;
        for (int o = 0; o < sock && o < d->nout; o++) k += node_output_available(nd, o);
        return NL_HEADER + 3.0f + NL_ROW * ((float)k + 0.5f);
    }
    int after = 0;
    for (int i = sock + 1; i < d->nin; i++) after += node_input_available(nd, i);
    float y = s->h[node] - 4.0f - NL_ROW * ((float)after + 0.5f);
    return y > NL_HEADER ? y : NL_HEADER + NL_ROW * 0.5f;
}

// --- The layered layout -----------------------------------------------------------------------------------------------

typedef struct NlV {
    int node;          // -1: a waypoint of a long link
    int col;
    float w, h, top;   // size and the room above
    float x, y;        // the node's corner
    float key;         // sort key of the sweeps
    int pos;           // place in its column
} NlV;

typedef struct NlE {
    int a, b;          // vertices: a feeds b (a in column c, b in c + 1 after the waypoints)
    int out_sock, in_sock;
} NlE;

typedef struct NlWork {
    NlV v[NL_MAX_V];
    int nv;
    NlE e[NL_MAX_E];
    int ne;
    int cols;
    int order[64][NL_MAX_V / 8]; // vertices of each column, in order (columns <= 64; per column <= 256)
    int clen[64];
    int best_order[64][NL_MAX_V / 8];
} NlWork;

#define NL_MAX_COLS 64
#define NL_MAX_PER_COL (NL_MAX_V / 8)

static float out_frac(const NodeTree* t, const NlV* v, int sock) {
    if (v->node < 0) return 0.5f;
    const NodeDef* d = node_def(t->nodes[v->node].type);
    int n = d ? d->nout : 1;
    return ((float)sock + 0.5f) / (float)(n > 0 ? n : 1) * 0.9f;
}

static float in_frac(const NodeTree* t, const NlV* v, int sock) {
    if (v->node < 0) return 0.5f;
    const NodeDef* d = node_def(t->nodes[v->node].type);
    int n = d ? d->nin : 1;
    return ((float)sock + 0.5f) / (float)(n > 0 ? n : 1) * 0.9f;
}

static int count_crossings(const NodeTree* t, const NlWork* W) {
    int n = 0;
    for (int i = 0; i < W->ne; i++)
        for (int j = i + 1; j < W->ne; j++) {
            const NlE *e1 = &W->e[i], *e2 = &W->e[j];
            if (W->v[e1->a].col != W->v[e2->a].col) continue;
            float a1 = (float)W->v[e1->a].pos + out_frac(t, &W->v[e1->a], e1->out_sock);
            float a2 = (float)W->v[e2->a].pos + out_frac(t, &W->v[e2->a], e2->out_sock);
            float b1 = (float)W->v[e1->b].pos + in_frac(t, &W->v[e1->b], e1->in_sock);
            float b2 = (float)W->v[e2->b].pos + in_frac(t, &W->v[e2->b], e2->in_sock);
            if ((a1 - a2) * (b1 - b2) < 0.0f) n++;
        }
    return n;
}

static NlWork* s_sort_w; // qsort's context
static int cmp_key(const void* pa, const void* pb) {
    const NlV *a = &s_sort_w->v[*(const int*)pa], *b = &s_sort_w->v[*(const int*)pb];
    if (a->key < b->key - 1e-6f) return -1;
    if (a->key > b->key + 1e-6f) return 1;
    return a->pos - b->pos; // stable: the place it had
}

static void set_positions(NlWork* W) {
    for (int c = 0; c < W->cols; c++)
        for (int i = 0; i < W->clen[c]; i++) W->v[W->order[c][i]].pos = i;
}

// One sweep: each column sorted by where its neighbors in the column before (forward) or after (backward) are.
static void sweep(const NodeTree* t, NlWork* W, bool forward) {
    int c0 = forward ? 1 : W->cols - 2, c1 = forward ? W->cols : -1, dc = forward ? 1 : -1;
    for (int c = c0; c != c1; c += dc) {
        for (int i = 0; i < W->clen[c]; i++) {
            NlV* v = &W->v[W->order[c][i]];
            float sum = 0.0f;
            int n = 0;
            for (int k = 0; k < W->ne; k++) {
                const NlE* e = &W->e[k];
                if (forward && &W->v[e->b] == v) {
                    sum += (float)W->v[e->a].pos + out_frac(t, &W->v[e->a], e->out_sock);
                    n++;
                } else if (!forward && &W->v[e->a] == v) {
                    sum += (float)W->v[e->b].pos + in_frac(t, &W->v[e->b], e->in_sock);
                    n++;
                }
            }
            v->key = n ? sum / (float)n : (float)v->pos + 0.45f; // no neighbor there: it keeps its place
        }
        s_sort_w = W;
        qsort(W->order[c], (size_t)W->clen[c], sizeof(int), cmp_key);
        for (int i = 0; i < W->clen[c]; i++) W->v[W->order[c][i]].pos = i;
    }
}

// Places a column's vertices at their wished heights (want[], NAN: right under the one before) without overlapping,
// keeping the order, then moves the column as one to be as near the wishes as it can.
static void settle_column(NlWork* W, int c, const float* want) {
    float bottom = -1e30f, shift = 0.0f;
    int nshift = 0;
    for (int i = 0; i < W->clen[c]; i++) {
        NlV* v = &W->v[W->order[c][i]];
        float gap = (v->node < 0 || (i > 0 && W->v[W->order[c][i - 1]].node < 0)) ? NODE_LAYOUT_GAP_Y * 0.5f : NODE_LAYOUT_GAP_Y;
        float lo = i ? bottom + gap + v->top : v->top;
        float w = isnan(want[i]) ? lo : want[i];
        v->y = i ? fmaxf(w, lo) : w;
        bottom = v->y + v->h;
        if (!isnan(want[i])) {
            shift += want[i] - v->y;
            nshift++;
        }
    }
    if (nshift) {
        shift /= (float)nshift;
        if (shift < 0.0f) // only upwards: the pushes went down; bringing the column back up keeps them apart
            for (int i = 0; i < W->clen[c]; i++) W->v[W->order[c][i]].y += shift;
    }
}

static void place_heights(const NodeTree* t, const NodeLayoutSizes* s, NlWork* W) {
    float want[NL_MAX_PER_COL];
    // right to left: each vertex lines its output up with the inputs it feeds
    for (int c = W->cols - 1; c >= 0; c--) {
        for (int i = 0; i < W->clen[c]; i++) {
            int vi = W->order[c][i];
            const NlV* v = &W->v[vi];
            float sum = 0.0f;
            int n = 0;
            for (int k = 0; k < W->ne; k++) {
                const NlE* e = &W->e[k];
                if (e->a != vi) continue;
                const NlV* b = &W->v[e->b];
                float in_y = b->node >= 0 ? node_layout_socket_y(t, s, b->node, e->in_sock, false) : b->h * 0.5f;
                float out_y = v->node >= 0 ? node_layout_socket_y(t, s, v->node, e->out_sock, true) : v->h * 0.5f;
                sum += b->y + in_y - out_y;
                n++;
            }
            want[i] = n ? sum / (float)n : NAN;
        }
        settle_column(W, c, want);
    }
    // left to right: the ones that feed nothing (outputs) line up with what feeds them
    for (int c = 1; c < W->cols; c++) {
        bool any = false;
        for (int i = 0; i < W->clen[c]; i++) {
            int vi = W->order[c][i];
            const NlV* v = &W->v[vi];
            bool feeds = false;
            float sum = 0.0f;
            int n = 0;
            for (int k = 0; k < W->ne; k++) {
                const NlE* e = &W->e[k];
                if (e->a == vi) feeds = true;
                if (e->b != vi) continue;
                const NlV* a = &W->v[e->a];
                float out_y = a->node >= 0 ? node_layout_socket_y(t, s, a->node, e->out_sock, true) : a->h * 0.5f;
                float in_y = v->node >= 0 ? node_layout_socket_y(t, s, v->node, e->in_sock, false) : v->h * 0.5f;
                sum += a->y + out_y - in_y;
                n++;
            }
            want[i] = feeds ? v->y : n ? sum / (float)n : v->y;
            any |= !feeds && n;
        }
        if (any) settle_column(W, c, want);
    }
}

// Lays out one component (its nodes listed), with its top-left at (0, 0); returns its size.
static void layout_component(const NodeTree* t, const NodeLayoutSizes* s, const int* nodes, int nn, const bool* in, NlWork* W,
                             float* out_x, float* out_y, float* cw, float* ch) {
    memset(W->clen, 0, sizeof W->clen);
    W->nv = 0;
    W->ne = 0;
    int vof[NT_MAX_NODES];
    for (int i = 0; i < NT_MAX_NODES; i++) vof[i] = -1;
    for (int i = 0; i < nn; i++) {
        NlV* v = &W->v[W->nv];
        memset(v, 0, sizeof *v);
        v->node = nodes[i];
        v->w = s->w[nodes[i]];
        v->h = s->h[nodes[i]];
        v->top = s->top[nodes[i]];
        vof[nodes[i]] = W->nv++;
    }
    // layers: the longest path to a node that feeds nothing (cycles: bounded by the passes)
    int layer[NT_MAX_NODES] = { 0 };
    for (int pass = 0; pass < nn; pass++) {
        bool changed = false;
        for (int l = 0; l < t->link_count; l++) {
            const NodeLink* k = &t->links[l];
            if (k->from == k->to || vof[k->from] < 0 || vof[k->to] < 0 || !in[k->from] || !in[k->to]) continue;
            if (layer[k->from] < layer[k->to] + 1) {
                layer[k->from] = layer[k->to] + 1;
                changed = true;
            }
        }
        if (!changed) break;
    }
    int maxl = 0;
    for (int i = 0; i < nn; i++) maxl = layer[nodes[i]] > maxl ? layer[nodes[i]] : maxl;
    if (maxl >= NL_MAX_COLS) maxl = NL_MAX_COLS - 1;
    W->cols = maxl + 1;
    for (int i = 0; i < nn; i++) {
        int l = layer[nodes[i]] > maxl ? maxl : layer[nodes[i]];
        W->v[vof[nodes[i]]].col = maxl - l;
    }
    // edges, with waypoints on the long ones
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* k = &t->links[l];
        if (k->from == k->to || vof[k->from] < 0 || vof[k->to] < 0) continue;
        int a = vof[k->from], b = vof[k->to];
        int ca = W->v[a].col, cb = W->v[b].col;
        if (cb <= ca) continue; // a cycle's back link: no say in the layout
        int prev = a, prev_sock = k->from_sock;
        for (int c = ca + 1; c < cb && W->nv < NL_MAX_V; c++) {
            NlV* d = &W->v[W->nv];
            memset(d, 0, sizeof *d);
            d->node = -1;
            d->col = c;
            d->h = NL_DUMMY_H;
            d->y = t->nodes[k->from].y; // first order: by where its link starts
            if (W->ne < NL_MAX_E) W->e[W->ne++] = (NlE){ prev, W->nv, prev_sock, 0 };
            prev = W->nv++;
            prev_sock = 0;
        }
        if (W->ne < NL_MAX_E) W->e[W->ne++] = (NlE){ prev, b, prev_sock, k->to_sock };
    }
    // the first order of each column: the nodes' heights now (what the user had)
    for (int i = 0; i < W->nv; i++) {
        NlV* v = &W->v[i];
        if (v->node >= 0) v->y = t->nodes[v->node].y;
        int c = v->col;
        if (W->clen[c] < NL_MAX_PER_COL) W->order[c][W->clen[c]++] = i;
    }
    for (int c = 0; c < W->cols; c++) {
        for (int i = 0; i < W->clen[c]; i++) {
            W->v[W->order[c][i]].key = W->v[W->order[c][i]].y;
            W->v[W->order[c][i]].pos = i;
        }
        s_sort_w = W;
        qsort(W->order[c], (size_t)W->clen[c], sizeof(int), cmp_key);
    }
    set_positions(W);
    // the sweeps, keeping the order with the fewest crossings
    int best = count_crossings(t, W);
    memcpy(W->best_order, W->order, sizeof W->order);
    for (int it = 0; it < 24 && best > 0; it++) {
        sweep(t, W, it % 2 == 0);
        int n = count_crossings(t, W);
        if (n < best) {
            best = n;
            memcpy(W->best_order, W->order, sizeof W->order);
        }
    }
    memcpy(W->order, W->best_order, sizeof W->order);
    set_positions(W);
    // columns: as wide as their widest node, the nodes against the column's right side (even link lengths)
    float x = 0.0f;
    for (int c = 0; c < W->cols; c++) {
        float colw = 0.0f;
        for (int i = 0; i < W->clen[c]; i++) colw = fmaxf(colw, W->v[W->order[c][i]].w);
        for (int i = 0; i < W->clen[c]; i++) {
            NlV* v = &W->v[W->order[c][i]];
            v->x = x + colw - v->w;
        }
        x += colw + (colw > 0.0f ? NODE_LAYOUT_GAP_X : NODE_LAYOUT_GAP_X * 0.5f);
    }
    place_heights(t, s, W);
    // the component's box (nodes and the room above them), moved to (0, 0)
    float x0 = 1e30f, y0 = 1e30f, x1 = -1e30f, y1 = -1e30f;
    for (int i = 0; i < W->nv; i++) {
        const NlV* v = &W->v[i];
        if (v->node < 0) continue;
        x0 = fminf(x0, v->x);
        y0 = fminf(y0, v->y - v->top);
        x1 = fmaxf(x1, v->x + v->w);
        y1 = fmaxf(y1, v->y + v->h);
    }
    for (int i = 0; i < W->nv; i++) {
        const NlV* v = &W->v[i];
        if (v->node < 0) continue;
        out_x[v->node] = v->x - x0;
        out_y[v->node] = v->y - y0;
    }
    *cw = x1 - x0;
    *ch = y1 - y0;
}

static int find_root(int* parent, int i) {
    while (parent[i] != i) i = parent[i] = parent[parent[i]];
    return i;
}

int node_layout_arrange(NodeTree* t, const NodeLayoutSizes* s, bool selected_only) {
    bool in[NT_MAX_NODES] = { 0 };
    int count = 0;
    for (int i = 0; i < t->node_count; i++) {
        in[i] = !selected_only || t->nodes[i].selected;
        count += in[i];
    }
    if (count == 0) return 0;
    // the old box (its top-left stays)
    float bx = 1e30f, by = 1e30f;
    for (int i = 0; i < t->node_count; i++)
        if (in[i]) {
            bx = fminf(bx, t->nodes[i].x);
            by = fminf(by, t->nodes[i].y - s->top[i]);
        }
    // components by the links between the arranged nodes
    int parent[NT_MAX_NODES], linked[NT_MAX_NODES] = { 0 };
    for (int i = 0; i < NT_MAX_NODES; i++) parent[i] = i;
    for (int l = 0; l < t->link_count; l++) {
        const NodeLink* k = &t->links[l];
        if (k->from < 0 || k->to < 0 || k->from >= t->node_count || k->to >= t->node_count) continue;
        if (!in[k->from] || !in[k->to] || k->from == k->to) continue;
        linked[k->from] = linked[k->to] = 1;
        int a = find_root(parent, k->from), b = find_root(parent, k->to);
        if (a != b) parent[a] = b;
    }
    NlWork* W = (NlWork*)malloc(sizeof *W);
    if (!W) return 0;
    float nx[NT_MAX_NODES], ny[NT_MAX_NODES];
    // components, the largest first (then by the place of their first node, for a stable result)
    int roots[NT_MAX_NODES], sizes[NT_MAX_NODES], nr = 0;
    for (int i = 0; i < t->node_count; i++) {
        if (!in[i] || !linked[i]) continue;
        int r = find_root(parent, i), k = 0;
        while (k < nr && roots[k] != r) k++;
        if (k == nr) {
            roots[nr] = r;
            sizes[nr++] = 0;
        }
        sizes[k]++;
    }
    for (int a = 1; a < nr; a++) // insertion sort by size (descending), stable
        for (int b = a; b > 0 && sizes[b] > sizes[b - 1]; b--) {
            int tr = roots[b], ts = sizes[b];
            roots[b] = roots[b - 1], sizes[b] = sizes[b - 1];
            roots[b - 1] = tr, sizes[b - 1] = ts;
        }
    float y = 0.0f, width = 0.0f;
    for (int k = 0; k < nr; k++) {
        int nodes[NT_MAX_NODES], nn = 0;
        for (int i = 0; i < t->node_count; i++)
            if (in[i] && linked[i] && find_root(parent, i) == roots[k]) nodes[nn++] = i;
        float cx[NT_MAX_NODES], cy[NT_MAX_NODES], cw = 0, ch = 0;
        layout_component(t, s, nodes, nn, in, W, cx, cy, &cw, &ch);
        for (int i = 0; i < nn; i++) {
            nx[nodes[i]] = cx[nodes[i]];
            ny[nodes[i]] = cy[nodes[i]] + y;
        }
        y += ch + NODE_LAYOUT_GAP_Y * 2.0f;
        width = fmaxf(width, cw);
    }
    // the nodes with no link: a row under the graphs (wrapping at the graphs' width, or 4 nodes when alone)
    float rx = 0.0f, row_h = 0.0f, wrap = width > 0.0f ? width : 0.0f;
    int in_row = 0;
    for (int i = 0; i < t->node_count; i++) {
        if (!in[i] || linked[i]) continue;
        bool full = wrap > 0.0f ? rx > 0.0f && rx + s->w[i] > wrap : in_row >= 4;
        if (full) {
            y += row_h + NODE_LAYOUT_GAP_Y;
            rx = 0.0f;
            row_h = 0.0f;
            in_row = 0;
        }
        nx[i] = rx;
        ny[i] = y + s->top[i];
        rx += s->w[i] + NODE_LAYOUT_GAP_Y;
        row_h = fmaxf(row_h, s->h[i] + s->top[i]);
        in_row++;
    }
    free(W);
    int moved = 0;
    for (int i = 0; i < t->node_count; i++) {
        if (!in[i]) continue;
        float x = bx + nx[i], yy = by + ny[i];
        x = roundf(x);
        yy = roundf(yy);
        if (fabsf(x - t->nodes[i].x) > 0.01f || fabsf(yy - t->nodes[i].y) > 0.01f) moved++;
        t->nodes[i].x = x;
        t->nodes[i].y = yy;
    }
    return moved ? count : 0;
}

// --- Tidying the selection -------------------------------------------------------------------------------------------

static const NodeLayoutSizes* s_sort_s;
static const NodeTree* s_sort_t;
static int cmp_x(const void* pa, const void* pb) {
    int a = *(const int*)pa, b = *(const int*)pb;
    float d = s_sort_t->nodes[a].x - s_sort_t->nodes[b].x;
    return d < 0 ? -1 : d > 0 ? 1 : a - b;
}
static int cmp_y(const void* pa, const void* pb) {
    int a = *(const int*)pa, b = *(const int*)pb;
    float d = (s_sort_t->nodes[a].y - s_sort_s->top[a]) - (s_sort_t->nodes[b].y - s_sort_s->top[b]);
    return d < 0 ? -1 : d > 0 ? 1 : a - b;
}

// Along x (or y): the nodes in order, each at least `gap` after the one before (from the first's place); spread: the
// same gap between all of them instead, kept between the first and the last (at least min_gap).
static void line_up(NodeTree* t, const NodeLayoutSizes* s, int* sel, int n, bool along_x, bool spread, float gap) {
    s_sort_t = t;
    s_sort_s = s;
    qsort(sel, (size_t)n, sizeof(int), along_x ? cmp_x : cmp_y);
    float first = along_x ? t->nodes[sel[0]].x : t->nodes[sel[0]].y - s->top[sel[0]];
    if (spread) {
        int last = sel[n - 1];
        float end = along_x ? t->nodes[last].x + s->w[last] : t->nodes[last].y + s->h[last];
        float sum = 0.0f;
        for (int i = 0; i < n; i++) sum += along_x ? s->w[sel[i]] : s->h[sel[i]] + s->top[sel[i]];
        gap = (end - first - sum) / (float)(n - 1);
        if (gap < NL_TIDY_GAP * 0.5f) gap = NL_TIDY_GAP * 0.5f;
    }
    float at = first;
    for (int i = 0; i < n; i++) {
        Node* nd = &t->nodes[sel[i]];
        if (along_x) {
            if (spread || i == 0 || nd->x < at) nd->x = at; // without spread: only pushed, never pulled
            at = nd->x + s->w[sel[i]] + gap;
        } else {
            float top = nd->y - s->top[sel[i]];
            if (spread || i == 0 || top < at) nd->y = at + s->top[sel[i]];
            at = nd->y + s->h[sel[i]] + gap;
        }
    }
}

int node_layout_tidy(NodeTree* t, const NodeLayoutSizes* s, NodeTidy op) {
    int sel[NT_MAX_NODES], n = 0;
    float ox[NT_MAX_NODES], oy[NT_MAX_NODES];
    for (int i = 0; i < t->node_count; i++) {
        ox[i] = t->nodes[i].x;
        oy[i] = t->nodes[i].y;
        if (t->nodes[i].selected) sel[n++] = i;
    }
    if (n < 2) return 0;
    int ref = t->active >= 0 && t->active < t->node_count && t->nodes[t->active].selected ? t->active : -1;
    switch (op) {
    case NODE_TIDY_ROW: {
        float mid = 0.0f;
        if (ref >= 0) mid = t->nodes[ref].y + s->h[ref] * 0.5f;
        else {
            for (int i = 0; i < n; i++) mid += t->nodes[sel[i]].y + s->h[sel[i]] * 0.5f;
            mid /= (float)n;
        }
        for (int i = 0; i < n; i++) t->nodes[sel[i]].y = roundf(mid - s->h[sel[i]] * 0.5f);
        line_up(t, s, sel, n, true, false, NL_TIDY_GAP); // side by side, none on top of another
        break;
    }
    case NODE_TIDY_COLUMN: {
        float left = 1e30f;
        if (ref >= 0) left = t->nodes[ref].x;
        else
            for (int i = 0; i < n; i++) left = fminf(left, t->nodes[sel[i]].x);
        for (int i = 0; i < n; i++) t->nodes[sel[i]].x = left;
        line_up(t, s, sel, n, false, false, NL_TIDY_GAP);
        break;
    }
    case NODE_TIDY_DISTRIBUTE_X: line_up(t, s, sel, n, true, true, 0.0f); break;
    case NODE_TIDY_DISTRIBUTE_Y: line_up(t, s, sel, n, false, true, 0.0f); break;
    case NODE_TIDY_STACK: {
        float x0 = 1e30f, x1 = -1e30f, y0 = 1e30f, y1 = -1e30f;
        for (int i = 0; i < n; i++) {
            const Node* nd = &t->nodes[sel[i]];
            x0 = fminf(x0, nd->x);
            x1 = fmaxf(x1, nd->x + s->w[sel[i]]);
            y0 = fminf(y0, nd->y - s->top[sel[i]]);
            y1 = fmaxf(y1, nd->y + s->h[sel[i]]);
        }
        bool along_x = x1 - x0 >= y1 - y0;
        s_sort_t = t;
        s_sort_s = s;
        qsort(sel, (size_t)n, sizeof(int), along_x ? cmp_x : cmp_y);
        float at = along_x ? t->nodes[sel[0]].x : t->nodes[sel[0]].y - s->top[sel[0]];
        for (int i = 0; i < n; i++) { // each right after the one before
            Node* nd = &t->nodes[sel[i]];
            if (along_x) {
                nd->x = at;
                at += s->w[sel[i]] + NL_TIDY_GAP;
            } else {
                nd->y = at + s->top[sel[i]];
                at = nd->y + s->h[sel[i]] + NL_TIDY_GAP;
            }
        }
        break;
    }
    }
    int moved = 0;
    for (int i = 0; i < t->node_count; i++) moved += fabsf(t->nodes[i].x - ox[i]) > 0.01f || fabsf(t->nodes[i].y - oy[i]) > 0.01f;
    return moved;
}

// --- Measures ----------------------------------------------------------------------------------------------------------

static bool seg_cross(float ax, float ay, float bx, float by, float cx, float cy, float dx, float dy) {
    float d1 = (bx - ax) * (cy - ay) - (by - ay) * (cx - ax), d2 = (bx - ax) * (dy - ay) - (by - ay) * (dx - ax);
    float d3 = (dx - cx) * (ay - cy) - (dy - cy) * (ax - cx), d4 = (dx - cx) * (by - cy) - (dy - cy) * (bx - cx);
    return ((d1 > 0) != (d2 > 0)) && ((d3 > 0) != (d4 > 0)) && d1 != 0 && d2 != 0 && d3 != 0 && d4 != 0;
}

int node_layout_crossings(const NodeTree* t, const NodeLayoutSizes* s) {
    int n = 0;
    for (int i = 0; i < t->link_count; i++)
        for (int j = i + 1; j < t->link_count; j++) {
            const NodeLink *a = &t->links[i], *b = &t->links[j];
            if (a->from == b->from || a->to == b->to) continue; // links sharing a node meet at it
            float ax = t->nodes[a->from].x + s->w[a->from], ay = t->nodes[a->from].y + node_layout_socket_y(t, s, a->from, a->from_sock, true);
            float bx = t->nodes[a->to].x, by = t->nodes[a->to].y + node_layout_socket_y(t, s, a->to, a->to_sock, false);
            float cx = t->nodes[b->from].x + s->w[b->from], cy = t->nodes[b->from].y + node_layout_socket_y(t, s, b->from, b->from_sock, true);
            float dx = t->nodes[b->to].x, dy = t->nodes[b->to].y + node_layout_socket_y(t, s, b->to, b->to_sock, false);
            n += seg_cross(ax, ay, bx, by, cx, cy, dx, dy);
        }
    return n;
}

bool node_layout_overlaps(const NodeTree* t, const NodeLayoutSizes* s, const bool* only) {
    for (int i = 0; i < t->node_count; i++)
        for (int j = i + 1; j < t->node_count; j++) {
            if (only && (!only[i] || !only[j])) continue;
            const Node *a = &t->nodes[i], *b = &t->nodes[j];
            if (a->x < b->x + s->w[j] - 0.5f && b->x < a->x + s->w[i] - 0.5f && a->y - s->top[i] < b->y + s->h[j] - 0.5f &&
                b->y - s->top[j] < a->y + s->h[i] - 0.5f)
                return true;
        }
    return false;
}
